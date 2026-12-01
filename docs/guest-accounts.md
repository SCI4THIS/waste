# Guest account records

The current libc account profile has one image-local passwd record, one group
record and one service record. Bootstrap restores root passwd/group and no
service. These records describe names, rather than process credentials; only
the [process kernel](guest-credentials.md) can change IDs and group membership.
This does not add NSS or parsers for mounted passwd, group or services files.

Private fixture setters copy all strings and member/alias vectors before
publishing an immutable record. A short shared-v1 mutex/mutation scope
serializes publication, interning and enumeration cursors. Allocation and
discarding duplicate candidates occur outside that scope. Failed allocation
sets ENOMEM and preserves the previous record and cursor. Setting a null name
clears the corresponding fixture. Identical versions reuse existing storage;
distinct versions retain guest heap until image teardown, keeping previously
returned strings valid across replacement. Inputs must remain stable during
the setter call, and applications must not modify returned strings/vectors.
These functions are not async-signal-safe.

Non-reentrant passwd/group/service results have compiler TLS structs in
shared-v1 and ordinary static structs in the single-thread legacy profile.
Another lookup of the same record family in the calling thread can overwrite
its struct. Reentrant passwd lookup selects and copies one immutable version,
so a concurrent replacement cannot change which account is returned halfway
through the operation. It returns error numbers directly, clears the result
pointer on failure/not-found, preserves errno, and checks all lengths before
writing the caller's struct or buffer. Null optional fields copy as empty
strings. Group and service reentrant APIs are not added here.

Enumeration cursors belong to the process. Each rewind allows one successful
claim across competing threads; end marks it exhausted. Lookups do not consume
the cursor, and successful fixture replacement rewinds its family. End-of-list
does not increment an unbounded counter. `getgrouplist` returns the base GID
and, when different, the configured group's GID if its member vector contains
the requested name. An insufficient capacity updates the required count and
leaves the output vector untouched.

`make -C src/aux test-java-accounts` installs both libc profiles and runs the
compiled C/C++ fixture (107 assertions; 108 with the worker launcher) plus
87 legacy account assertions (88 with the launcher). The compiled observer
checks independent result addresses, concurrent long-field replacement and
lookup consistency, copied input/member/alias ownership, shared cursor claims,
capacity errors, allocation-exhaustion rollback/recovery and repeated-value
storage reuse. WAST owns the expectations. Browser gates accept
`--java-accounts=build/aux/java/account-probes`; `embedding.mjs` uses a
space-separated directory argument and compares the native observation bytes.
