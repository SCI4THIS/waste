# WASTE Java image discovery

The static Zero JVM uses the guest VFS to locate its Java runtime image. An
explicit `WASTE_JAVA_HOME` takes precedence and must be an absolute path to a
valid image; an empty, relative, missing or invalid explicit value fails VM
initialization rather than silently selecting a different image. Otherwise,
when the resolved executable is under `<home>/bin/`, a valid colocated image
is selected. If none exists, the installed package path
`/usr/lib/jvm/waste-openjdk-21` is used. Discovery does not depend on the
current directory or `argv[0]`. Guest `realpath` canonicalizes the selected
home, including symlinks.

The full image is built with `jlink --compress=2`. Its single `lib/modules`
container retains all classes, resources and debug information; libjimage uses
the statically linked ZIP inflater to decompress entries on demand. Installation
and offline HTML packaging use that compressed container directly, without an
external download or an extraction step at startup.

The 2026-12-01 compressed full image is 59,139,500 bytes (56.4 MiB), down from
134,757,751 bytes (128.5 MiB). All 26,337 extracted classes/resources are
byte-identical to the previous image and the launcher is unchanged. Generated
comparison, native/browser acceptance and package-size receipts are under
`build/java-compression/`. Entry compression adds class-loading work and can
increase the HTML's size because the outer VFS compression gains less from
already-compressed entries; the full page still passes its existing budget.

A candidate is valid when its `lib/modules` is a regular file or its
`modules/java.base` is a directory, matching the modular and exploded layouts
accepted by HotSpot's boot-path code. This is a layout check: it does not
verify module contents, version correspondence or native-library closure. The
latter checks belong to image construction and Java execution acceptance.
Oversized paths and inaccessible candidates fail; the bounded resolver leaves
its output unchanged on failure.

HotSpot sets `java.home` to the selected canonical path and
`sun.boot.library.path` to its `lib` directory, then calls the upstream
`os::set_boot_path`. `java.library.path` retains `LD_LIBRARY_PATH`, including
an explicitly empty leading component, before the guest shared-v1 directories
`/usr/lib/waste/shared-v1:/lib/waste/shared-v1`. Extension paths are derived
from the selected home and `/usr/java/packages/lib/ext`. The static JVM's
`os::jvm_path` identifies the actual guest executable; it does not pretend a
separate `libjvm.so` was loaded.

`make -C src/aux test-java-zero-java-home` runs compiled probes against the
actual resolver, property initializer and upstream boot-path implementation.
The property probe uses isolated property storage and a boot-path observer;
the separate boot-path probe links the real HotSpot implementation with test
property/heap/logging scaffolding. They cover missing and malformed images,
absolute overrides, symlinks, output bounds, modular and exploded layouts,
search paths, cwd changes and relocated re-exec. Synthetic empty markers stand
in for images during these tests. The native sanitizer, production worker,
offline Bash page, direct and Node-worker command sessions, and offline
Chromium Blob worker run the probes. No target image or successful JVM startup
is implied.
