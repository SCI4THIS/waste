#!/usr/bin/env python3
"""Compile and run canonical Java acceptance probes in the installed guest."""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib

REPO = Path(__file__).resolve().parents[3]
FIXTURES = REPO / "src/vfs/root/test/aux/java"
# Host JDK 21: canonical names, aliases and per-provider encoding/decoding vectors.
CHARSET_INVENTORY_SHA256 = "4ae1ddcfda080a353a00d03230af120ba8e2283d805149a1b01105f63775341b"
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPO / "src/html-rt/tools"))
from wasm_signatures import inspect


def javac_path() -> Path:
    home = os.environ.get("WASTE_JAVA_BOOT_JDK")
    candidate = Path(home).expanduser() / "bin/javac" if home else None
    if candidate is None:
        found = shutil.which("javac")
        candidate = Path(found).resolve() if found else None
    if candidate is None or not candidate.is_file():
        raise ValueError("host javac not found; run java-audit or set WASTE_JAVA_BOOT_JDK")
    return candidate


def run_guest(runner: Path, root: Path, module: Path, staged: list[tuple[str, Path]],
              arguments: list[str], expected: str | None = None,
              timeout_ms: int = 120000, guest_env: list[str] | None = None,
              expected_status: int = 0) -> str:
    command = [str(runner), "--vfs-root", str(root), "--timeout-ms", str(timeout_ms)]
    for value in guest_env or ():
        command.extend(("--env", value))
    for guest_path, host_path in staged:
        command.extend(("--stage-file", guest_path, "644", str(host_path)))
    command.extend((str(module), *arguments))
    result = subprocess.run(command, cwd=REPO, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            check=False)
    if result.returncode != expected_status:
        raise RuntimeError(f"guest command returned {result.returncode}, expected {expected_status}: "
                           f"{command!r}\n{result.stdout}")
    if expected is not None and result.stdout != expected:
        raise RuntimeError(f"unexpected guest output: expected {expected!r}, got {result.stdout!r}")
    return result.stdout


def check_file_heap(runner: Path, root: Path, module: Path, classes: Path) -> None:
    run_guest(runner, root, module,
              [("/tmp/JavaGcPressureProbe.class", classes / "JavaGcPressureProbe.class")],
              ["-Xms4m", "-Xmx16m", "-XX:AllocateHeapAt=/tmp",
               "-cp", "/tmp", "JavaGcPressureProbe"],
              "Java GC pressure: weak reference cleared, 16 live roots preserved, "
              "83886080 bytes allocated\n", timeout_ms=300000)


def check_mapped_buffers(runner: Path, root: Path, module: Path, classes: Path) -> None:
    run_guest(runner, root, module,
              [("/tmp/JavaMappedBufferProbe.class", classes / "JavaMappedBufferProbe.class")],
              ["-Xms4m", "-Xmx16m", "-cp", "/tmp", "JavaMappedBufferProbe"],
              "Java mapped buffers: offsets, shared/private/readonly coherence, force/load, "
              "resize, threads, closed/unlinked lifetime and zero length passed\n",
              timeout_ms=300000)


def check_native_faults(runner: Path, root: Path, module: Path, classes: Path,
                        library: Path, output: Path, modes: list[int] | None = None) -> None:
    library = library.resolve(strict=True)
    staged = [("/tmp/JavaExternalJniFaultProbe.class", classes / "JavaExternalJniFaultProbe.class"),
              ("/tmp/java-external-jni-fault.so.wasm", library)]
    statuses = [127, 127, 127, 127, 135, 139, 139, 127, 127, 134, 134]
    timeout = 300000 if "sanitize" in runner.name else 120000
    results = []
    for mode in range(11) if modes is None else modes:
        text = run_guest(runner, root, module, staged,
                         ["-cp", "/tmp", "JavaExternalJniFaultProbe", str(mode)],
                         timeout_ms=timeout, expected_status=statuses[mode])
        if (f"before-external-jni-fault {mode}\n" not in text or
                "after-external-jni-fault" in text or "unexpected-fatal-shutdown-hook" in text or
                (mode == 10 and "WASTE injected JNI FatalError" not in text)):
            raise RuntimeError(f"native fault {mode} did not reach its expected fatal boundary: {text}")
        recovered = run_guest(runner, root, module, [], ["-version"], timeout_ms=timeout)
        if "OpenJDK Zero VM" not in recovered:
            raise RuntimeError(f"native recovery after fault {mode}: {recovered}")
        results.append({"mode": mode, "status": statuses[mode], "output": text, "recovered": recovered})
        print(f"PASS native fatal fault {mode} and next Java command", flush=True)
    output.write_text(json.dumps({"format": 1, "runner": str(runner), "results": results,
        "classes_sha256": hashlib.sha256(staged[0][1].read_bytes()).hexdigest(),
        "library_sha256": hashlib.sha256(library.read_bytes()).hexdigest()}, indent=2) + "\n")


def check_graphviz_output(output: str) -> tuple[int, int]:
    match = re.fullmatch(
        r"Java Graphviz pipe: large graph 512 nodes, (\d+) SVG bytes, "
        r"(\d+) stderr bytes\n", output)
    if not match or min(map(int, match.groups())) < 64 * 1024:
        raise RuntimeError(f"unexpected large Graphviz probe output: {output!r}")
    return int(match[1]), int(match[2])


def make_archive(path: Path, include_legacy_name: bool = False) -> None:
    with zipfile.ZipFile(path, "w") as archive:
        archive.comment = b"WASTE archive comment"
        archive.writestr("META-INF/MANIFEST.MF",
                         b"Manifest-Version: 1.0\r\nMain-Class: JavaArchiveProbe\r\n"
                         b"X-Probe: WASTE archive acceptance\r\n"
                         b"Multi-Release: true\r\n\r\n"
                         b"Name: stored.txt\r\nX-Entry: stored-section\r\n\r\n")
        archive.writestr("compressed/", b"")
        stored = zipfile.ZipInfo("stored.txt")
        stored.compress_type = zipfile.ZIP_STORED
        stored.comment = b"stored entry comment"
        archive.writestr(stored, b"stored payload\n")
        archive.writestr("compressed/greek.txt", "γειά σου κόσμε\n".encode(),
                         compress_type=zipfile.ZIP_DEFLATED)
        archive.writestr("unicode/π.txt", b"Unicode path\n",
                         compress_type=zipfile.ZIP_DEFLATED)
        archive.writestr("versioned.txt", b"base version\n")
        archive.writestr("META-INF/versions/9/versioned.txt", b"version 9\n")
        archive.writestr("META-INF/versions/21/versioned.txt", b"version 21\n")
        if include_legacy_name:
            archive.writestr("x.txt", b"CP437 entry name\n")
    if include_legacy_name:
        archive_bytes = path.read_bytes()
        if archive_bytes.count(b"x.txt") != 2:
            raise RuntimeError("expected two ZIP filename records for the CP437 entry")
        archive_bytes = archive_bytes.replace(b"x.txt", b"\x82.txt")
        path.write_bytes(archive_bytes)
        with zipfile.ZipFile(path) as check:
            if "é.txt" not in check.namelist():
                raise RuntimeError("fixture CP437 filename was not encoded as intended")


def make_descriptor_archive(path: Path) -> None:
    class DataDescriptorBuffer(io.BytesIO):
        def seek(self, *args, **kwargs):
            raise OSError("archive fixture is intentionally not seekable")

    buffer = DataDescriptorBuffer()
    with zipfile.ZipFile(buffer, "w") as archive:
        archive.writestr("descriptor.txt", b"streamed with data descriptor\n",
                         compress_type=zipfile.ZIP_DEFLATED)
    archive_bytes = buffer.getvalue()
    path.write_bytes(archive_bytes)
    with zipfile.ZipFile(path) as check:
        if not check.infolist() or any(
                not int.from_bytes(archive_bytes[entry.header_offset + 6:
                                                 entry.header_offset + 8], "little") & 0x08
                for entry in check.infolist()):
            raise RuntimeError("archive fixture must use ZIP data descriptors for every entry")


def make_corrupt_descriptor_archive(source: Path, destination: Path) -> None:
    archive = bytearray(source.read_bytes())
    with zipfile.ZipFile(source) as check:
        entry = check.getinfo("descriptor.txt")
        if not entry.flag_bits & 0x08:
            raise RuntimeError("data-descriptor entry lacks the descriptor flag")
        name_length = int.from_bytes(archive[entry.header_offset + 26:
                                             entry.header_offset + 28], "little")
        extra_length = int.from_bytes(archive[entry.header_offset + 28:
                                              entry.header_offset + 30], "little")
        data_start = entry.header_offset + 30 + name_length + extra_length
        descriptor = data_start + entry.compress_size
        if archive[descriptor:descriptor + 4] != b"PK\x07\x08" or descriptor + 16 > len(archive):
            raise RuntimeError("data-descriptor fixture has no complete signed descriptor")
        descriptor_crc = int.from_bytes(archive[descriptor + 4:descriptor + 8], "little")
        if descriptor_crc != entry.CRC:
            raise RuntimeError("valid data-descriptor CRC does not match central directory")
    archive[descriptor + 4] ^= 1
    destination.write_bytes(archive)
    damaged_crc = int.from_bytes(archive[descriptor + 4:descriptor + 8], "little")
    if damaged_crc == entry.CRC:
        raise RuntimeError("data-descriptor CRC mutation did not change its value")


def make_cp437_archive(path: Path) -> None:
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr("x.txt", b"CP437 entry name\n")
    archive_bytes = path.read_bytes()
    if archive_bytes.count(b"x.txt") != 2:
        raise RuntimeError("expected two ZIP filename records for the CP437 entry")
    path.write_bytes(archive_bytes.replace(b"x.txt", b"\x82.txt"))
    with zipfile.ZipFile(path) as check:
        if "é.txt" not in check.namelist():
            raise RuntimeError("fixture CP437 filename was not encoded as intended")


def make_unicode_extra_archive(path: Path, corrupt_crc: bool = False) -> None:
    raw_name = b"legacy.txt"
    unicode_name = "π.txt".encode("utf-8")
    crc = zlib.crc32(raw_name) ^ (1 if corrupt_crc else 0)
    path_field = struct.pack("<HHBI", 0x7075, 5 + len(unicode_name), 1, crc) + unicode_name
    comment = "comment π".encode("utf-8")
    comment_field = struct.pack("<HHBI", 0x6375, 5 + len(comment), 1,
                                zlib.crc32(b"")) + comment
    entry = zipfile.ZipInfo(raw_name.decode("ascii"))
    entry.extra = path_field + comment_field
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr(entry, b"Unicode extra fields\n")
    archive_bytes = path.read_bytes()
    if (archive_bytes.count(raw_name) != 2 or archive_bytes.count(path_field) != 2 or
            archive_bytes.count(comment_field) != 2):
        raise RuntimeError("Unicode ZIP extra-field fixture was not preserved")


def make_crc_corrupt_archive(source: Path, destination: Path) -> None:
    archive = bytearray(source.read_bytes())
    with zipfile.ZipFile(source) as check:
        entry = check.getinfo("stored.txt")
        if entry.compress_type != zipfile.ZIP_STORED:
            raise RuntimeError("CRC fixture entry must be stored")
        name_length = int.from_bytes(archive[entry.header_offset + 26:
                                             entry.header_offset + 28], "little")
        extra_length = int.from_bytes(archive[entry.header_offset + 28:
                                              entry.header_offset + 30], "little")
        payload = entry.header_offset + 30 + name_length + extra_length
        archive[payload] ^= 1
    destination.write_bytes(archive)
    with zipfile.ZipFile(destination) as check:
        if check.testzip() != "stored.txt":
            raise RuntimeError("CRC-corrupt ZIP fixture was not detected by the host verifier")


def make_zip64_archive(path: Path, source: Path) -> None:
    archive = bytearray(source.read_bytes())
    eocd = archive.rfind(b"PK\x05\x06")
    if eocd < 0 or eocd + 22 > len(archive):
        raise RuntimeError("ZIP64 fixture source has no complete end record")
    comment_length = struct.unpack_from("<H", archive, eocd + 20)[0]
    if eocd + 22 + comment_length != len(archive):
        raise RuntimeError("ZIP64 fixture source has an invalid end record")
    entries = struct.unpack_from("<H", archive, eocd + 10)[0]
    cd_size, cd_offset = struct.unpack_from("<II", archive, eocd + 12)
    if entries == 0xFFFF or cd_size == 0xFFFFFFFF or cd_offset == 0xFFFFFFFF:
        raise RuntimeError("ZIP64 fixture source is already ZIP64")

    cursor = cd_offset
    promoted = False
    for _ in range(entries):
        if archive[cursor:cursor + 4] != b"PK\x01\x02":
            raise RuntimeError("ZIP64 fixture has a malformed central directory")
        name_length, extra_length, entry_comment_length = struct.unpack_from(
            "<HHH", archive, cursor + 28)
        name_start = cursor + 46
        extra_start = name_start + name_length
        next_entry = extra_start + extra_length + entry_comment_length
        name = archive[name_start:extra_start].decode("utf-8")
        extra_added = 0
        if name == "compressed/greek.txt":
            compressed_size, uncompressed_size = struct.unpack_from("<II", archive,
                                                                     cursor + 20)
            local_offset = struct.unpack_from("<I", archive, cursor + 42)[0]
            zip64_extra = struct.pack("<HHQQQ", 0x0001, 24, uncompressed_size,
                                      compressed_size, local_offset)
            archive[extra_start:extra_start + extra_length] = (
                archive[extra_start:extra_start + extra_length] + zip64_extra)
            struct.pack_into("<H", archive, cursor + 30, extra_length + len(zip64_extra))
            struct.pack_into("<II", archive, cursor + 20, 0xFFFFFFFF, 0xFFFFFFFF)
            struct.pack_into("<I", archive, cursor + 42, 0xFFFFFFFF)
            extra_added = len(zip64_extra)
            cd_size += extra_added
            promoted = True
        cursor = next_entry + extra_added
    if not promoted or cursor != cd_offset + cd_size:
        raise RuntimeError("ZIP64 fixture did not promote exactly one valid entry")

    eocd = archive.rfind(b"PK\x05\x06")
    if eocd < 0:
        raise RuntimeError("ZIP64 fixture lost its end record")

    zip64_end = struct.pack("<4sQHHIIQQQQ", b"PK\x06\x06", 44, 45, 45,
                            0, 0, entries, entries, cd_size, cd_offset)
    locator = struct.pack("<4sIQI", b"PK\x06\x07", 0, eocd, 1)
    struct.pack_into("<HHII", archive, eocd + 8, 0xFFFF, 0xFFFF,
                     0xFFFFFFFF, 0xFFFFFFFF)
    struct.pack_into("<HH", archive, eocd + 4, 0, 0)
    path.write_bytes(archive[:eocd] + zip64_end + locator + archive[eocd:])


def sign_archive(path: Path, keystore: Path) -> None:
    jdk_bin = javac_path().parent
    keytool = jdk_bin / "keytool"
    jarsigner = jdk_bin / "jarsigner"
    if not keytool.is_file() or not jarsigner.is_file():
        raise ValueError("host JDK keytool and jarsigner are required for signed-JAR acceptance")
    if not keystore.is_file():
        subprocess.run([str(keytool), "-genkeypair", "-alias", "waste-archive-test",
                        "-keystore", str(keystore), "-storetype", "PKCS12",
                        "-storepass", "changeit", "-keypass", "changeit",
                        "-dname", "CN=WASTE archive acceptance", "-keyalg", "RSA",
                        "-validity", "1", "-noprompt"], check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    subprocess.run([str(jarsigner), "-keystore", str(keystore), "-storepass", "changeit",
                    "-keypass", "changeit", "-digestalg", "SHA-256", "-sigalg",
                    "SHA256withRSA", str(path), "waste-archive-test"], check=True,
                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", required=True, type=Path)
    parser.add_argument("--vfs-root", type=Path, default=REPO / "src/vfs")
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/java/runtime-tests")
    parser.add_argument("--process-only", action="store_true",
                        help="run only the ProcessBuilder and child-reaping probe")
    parser.add_argument("--graphviz-only", action="store_true",
                        help="run only the Graphviz pipe and large-output probe")
    parser.add_argument("--stack-metrics-only", action="store_true",
                        help="measure sampled Java stack depth during launcher startup")
    parser.add_argument("--classloader-only", action="store_true",
                        help="run only the concurrent class-loading probe")
    parser.add_argument("--thread-semantics-only", action="store_true",
                        help="run only Java thread, exception and stack-overflow acceptance")
    parser.add_argument("--gc-only", action="store_true",
                        help="run only concurrent Java GC root and safepoint acceptance")
    parser.add_argument("--file-heap-only", action="store_true",
                        help="run GC pressure with a 4–16 MiB file-backed Java heap")
    parser.add_argument("--mapped-buffers-only", action="store_true",
                        help="run Java NIO file-mapping lifetime, coherence and error acceptance")
    parser.add_argument("--faults-only", action="store_true",
                        help="run fatal JNI faults and subsequent native Java commands")
    parser.add_argument("--fault-library", type=Path,
                        default=REPO / "build/aux/java/external-jni/java-external-jni-fault.so.wasm")
    parser.add_argument("--fault-mode", type=int, choices=range(11), action="append",
                        help="select individual native fault modes for sanitizer runs")
    parser.add_argument("--stream-only", action="store_true",
                        help="run only stream and charset acceptance")
    parser.add_argument("--jar-only", action="store_true",
                        help="run only explicit JarFile/JarInputStream acceptance")
    parser.add_argument("--shutdown-only", action="store_true",
                        help="run only JVM shutdown and error-result acceptance")
    parser.add_argument("--external-jni-only", action="store_true",
                        help="run only the guest .so.wasm JNI loading probe")
    parser.add_argument("--external-jni", type=Path,
                        help="host path to the guest .so.wasm JNI library")
    parser.add_argument("--loader-unload-only", action="store_true",
                        help="run the Java-controlled resumable native unload probe")
    parser.add_argument("--loader-unload", type=Path,
                        help="directory containing the JNI unload controller and target DSOs")
    parser.add_argument("--loader-dependencies", action="store_true",
                        help="verify yielding dependency teardown through JNI")
    parser.add_argument("--classloader-unload-only", action="store_true",
                        help="run automatic JDK class-loader native library unloading")
    parser.add_argument("--javac-only", action="store_true",
                        help="run installed guest /usr/bin/javac compilation and execution acceptance")
    args = parser.parse_args()
    try:
        runner = args.runner.resolve(strict=True)
        root = args.vfs_root.resolve(strict=True)
        build = args.build_dir.resolve()
        if not build.is_relative_to((REPO / "build").resolve()):
            raise ValueError("Java test outputs must be inside repository build/")
        module = root / "usr/bin/java"
        if not module.is_file():
            raise ValueError("installed /usr/bin/java is missing; run install-java first")
        classes = build / "classes"
        classes.mkdir(parents=True, exist_ok=True)
        sources = ([FIXTURES / name for name in
                    ("JavaClassLoaderUnloadProbe.java", "JavaUnloadLibraryOwner.java")]
                   if args.classloader_unload_only else
                   [FIXTURES / "JavaLoaderUnloadProbe.java"] if args.loader_unload_only else
                   [FIXTURES / "JavaShutdownProbe.java"] if args.shutdown_only else
                   [FIXTURES / name for name in
                    ("JavaExternalJniProbe.java", "JavaJniBlockedGcProbe.java")]
                   if args.external_jni_only else
                   [FIXTURES / "JavaArchiveProbe.java"] if args.jar_only else
                   [FIXTURES / "JavaStreamEncodingProbe.java"] if args.stream_only else
                   [FIXTURES / "JavaGraphvizProcessProbe.java"] if args.graphviz_only else
                   [] if (args.stack_metrics_only or args.javac_only) else
                   [FIXTURES / "JavaProcessBuilderProbe.java"] if args.process_only else
                   [FIXTURES / name for name in
                    ("JavaClassLoaderRaceProbe.java", "JavaClassLoaderRaceTarget.java")]
                   if args.classloader_only else
                   [FIXTURES / "JavaThreadSemanticsProbe.java"]
                   if args.thread_semantics_only else
                   [FIXTURES / "JavaExternalJniFaultProbe.java"] if args.faults_only else
                   [FIXTURES / "JavaMappedBufferProbe.java"] if args.mapped_buffers_only else
                   [FIXTURES / "JavaGcPressureProbe.java"] if args.file_heap_only else
                   [FIXTURES / "JavaGcThreadProbe.java"] if args.gc_only else
                   [FIXTURES / name for name in
                    ("HelloSimple.java", "JavaResourceProbe.java", "JavaFilesProbe.java",
                     "JavaThreadsProbe.java", "JavaLambdaProbe.java",
                     "JavaClassLoaderRaceProbe.java", "JavaClassLoaderRaceTarget.java",
                     "JavaProcessBuilderProbe.java", "JavaGraphvizProcessProbe.java",
                     "JavaGcPressureProbe.java", "JavaGcThreadProbe.java",
                     "JavaThreadSemanticsProbe.java", "JavaStreamEncodingProbe.java",
                     "JavaArchiveProbe.java", "JavaMappedBufferProbe.java",
                     "JavaExternalJniFaultProbe.java")])
        for source in sources:
            if not source.is_file():
                raise ValueError(f"missing canonical Java fixture: {source}")
        if sources:
            subprocess.run([str(javac_path()), "--release", "21", "-d", str(classes),
                            *(str(source) for source in sources)], check=True)

        if args.javac_only:
            javac = root / "usr/bin/javac"
            ctsym = root / "usr/lib/jvm/waste-openjdk-21/lib/ct.sym"
            bash = root / "usr/bin/bash"
            if not javac.is_file() or not ctsym.is_file():
                raise ValueError("installed /usr/bin/javac or lib/ct.sym is missing; run install-java first")
            output = run_guest(
                runner, root, bash, [],
                ["--norc", "-c",
                 "/usr/bin/javac -J-Xmx64m -version && "
                 "/usr/bin/javac -J-Xmx64m -d /tmp /root/test/aux/java/HelloSimple.java && "
                 "/usr/bin/java -cp /tmp HelloSimple"],
                timeout_ms=720000,
            )
            if "javac 21." not in output or "hello from Java\n" not in output:
                raise RuntimeError(f"unexpected guest javac output: {output!r}")
            print("Java guest javac acceptance passed: /usr/bin/javac -J-Xmx64m -version, compile and java run")
            return 0
        if args.process_only:
            run_guest(runner, root, module,
                      [("/tmp/JavaProcessBuilderProbe.class",
                        classes / "JavaProcessBuilderProbe.class")],
                      ["-cp", "/tmp", "JavaProcessBuilderProbe"],
                      "Java ProcessBuilder and pipe: child output\n", timeout_ms=600000)
            print("Java child-process acceptance passed: two 16-child launch/reap waves "
                  "(32 children), 256 KiB bidirectional pipe backpressure, graceful and "
                  "forced termination with reaping")
            return 0
        if args.faults_only:
            check_native_faults(runner, root, module, classes, args.fault_library,
                                build / "fault-native-results.json", args.fault_mode)
            return 0
        if args.mapped_buffers_only:
            check_mapped_buffers(runner, root, module, classes)
            print("Java mapped-buffer acceptance passed")
            return 0
        if args.file_heap_only:
            check_file_heap(runner, root, module, classes)
            print("Java file-backed heap acceptance passed: AllocateHeapAt, 4–16 MiB heap, "
                  "80 MiB allocation, weak-reference collection and 16 live roots")
            return 0
        if args.gc_only:
            run_guest(runner, root, module,
                      [(f"/tmp/{name}.class", classes / f"{name}.class") for name in
                       ("JavaGcThreadProbe", "JavaGcThreadProbe$Worker",
                        "JavaGcThreadProbe$SleepWorker",
                        "JavaGcThreadProbe$RunnableWorker")],
                      ["-Xms4m", "-Xmx16m", "-cp", "/tmp", "JavaGcThreadProbe"],
                      "Java GC safepoint: 4 parked roots, runnable root and sleeping VM-transition root preserved, "
                      "83886080 bytes allocated\n", timeout_ms=300000)
            print("Java concurrent GC root acceptance passed: parked, runnable and sleeping threads")
            return 0
        if args.graphviz_only:
            output = run_guest(runner, root, module,
                               [("/tmp/JavaGraphvizProcessProbe.class",
                                 classes / "JavaGraphvizProcessProbe.class")],
                               ["-cp", "/tmp", "JavaGraphvizProcessProbe"],
                               timeout_ms=120000)
            svg_bytes, stderr_bytes = check_graphviz_output(output)
            print(f"Java Graphviz child acceptance passed: 512 nodes, {svg_bytes} SVG bytes, "
                  f"{stderr_bytes} stderr bytes, concurrent pipe drains, 15-second child deadline")
            return 0
        if args.stream_only:
            run_guest(runner, root, module,
                      [(f"/tmp/{name}.class", classes / f"{name}.class")
                       for name in ("JavaStreamEncodingProbe",
                                    "JavaStreamEncodingProbe$1", "JavaStreamEncodingProbe$2")],
                      ["-Xmx64m", "-cp", "/tmp", "JavaStreamEncodingProbe", "--provider-inventory"],
                      "Java charset inventory SHA-256: " + CHARSET_INVENTORY_SHA256 + "\n" + "Java streams and encodings: mark/reset, data streams, incremental/stateful streams, UTF-8/UTF-16, ASCII, ISO-8859-1/2/15, Windows-1251/1252, KOI8-R, Shift_JIS, GBK/GB18030, EUC-JP/EUC-KR, ISO-2022-JP, Big5, IBM037 and 173 charset providers passed\n", timeout_ms=300000)
            print("Java stream and charset acceptance passed: bounded reads, mark/reset, data streams, incremental/stateful streams, UTF-8/UTF-16, ASCII, ISO-8859-1/2/15, Windows-1251/1252, KOI8-R, Shift_JIS, GBK/GB18030, EUC-JP/EUC-KR, ISO-2022-JP, Big5, IBM037, 173 native charset providers, malformed-input actions and line endings")
            return 0
        if args.jar_only:
            archive = build / "JavaArchiveProbe.jar"
            descriptor_archive = build / "JavaArchiveDescriptorProbe.jar"
            corrupt_descriptor_archive = build / "JavaArchiveCorruptDescriptorProbe.jar"
            signed_archive = build / "JavaArchiveSignedProbe.jar"
            cp437_archive = build / "JavaArchiveCp437Probe.zip"
            zip64_archive = build / "JavaArchiveZip64Probe.jar"
            corrupt_archive = build / "JavaArchiveCorruptCrcProbe.jar"
            unicode_extra_archive = build / "JavaArchiveUnicodeExtraProbe.zip"
            bad_unicode_extra_archive = build / "JavaArchiveBadUnicodeExtraProbe.zip"
            make_archive(archive, include_legacy_name=False)
            make_descriptor_archive(descriptor_archive)
            make_corrupt_descriptor_archive(descriptor_archive, corrupt_descriptor_archive)
            make_cp437_archive(cp437_archive)
            make_zip64_archive(zip64_archive, archive)
            make_crc_corrupt_archive(archive, corrupt_archive)
            make_unicode_extra_archive(unicode_extra_archive)
            make_unicode_extra_archive(bad_unicode_extra_archive, corrupt_crc=True)
            make_archive(signed_archive, include_legacy_name=False)
            sign_archive(signed_archive, build / "JavaArchiveSigning.p12")
            bad_signed = build / "JavaArchiveBadSignatureProbe.jar"
            make_crc_corrupt_archive(signed_archive, bad_signed)
            run_guest(runner, root, module,
                      [("/tmp/JavaArchiveProbe.class", classes / "JavaArchiveProbe.class"),
                       ("/tmp/JavaArchiveProbe.jar", archive),
                       ("/tmp/JavaArchiveDescriptorProbe.jar", descriptor_archive),
                       ("/tmp/JavaArchiveCorruptDescriptorProbe.jar",
                        corrupt_descriptor_archive),
                       ("/tmp/JavaArchiveCp437Probe.zip", cp437_archive),
                       ("/tmp/JavaArchiveSignedProbe.jar", signed_archive),
                       ("/tmp/JavaArchiveZip64Probe.jar", zip64_archive),
                       ("/tmp/JavaArchiveCorruptCrcProbe.jar", corrupt_archive),
                       ("/tmp/JavaArchiveUnicodeExtraProbe.zip", unicode_extra_archive),
                       ("/tmp/JavaArchiveBadUnicodeExtraProbe.zip",
                        bad_unicode_extra_archive),
                       ("/tmp/JavaArchiveBadSignatureProbe.jar", bad_signed)],
                      ["-cp", "/tmp", "JavaArchiveProbe", "/tmp/JavaArchiveProbe.jar",
                       "/tmp/JavaArchiveDescriptorProbe.jar", "/tmp/JavaArchiveSignedProbe.jar",
                       "/tmp/JavaArchiveCp437Probe.zip", "/tmp/JavaArchiveZip64Probe.jar",
                       "/tmp/JavaArchiveCorruptCrcProbe.jar",
                       "/tmp/JavaArchiveCorruptDescriptorProbe.jar",
                       "/tmp/JavaArchiveUnicodeExtraProbe.zip",
                       "/tmp/JavaArchiveBadUnicodeExtraProbe.zip",
                       "/tmp/JavaArchiveBadSignatureProbe.jar"],
                      "Java JAR streams: manifest sections, stored/deflated entries, CRC, corrupt-CRC rejection, data descriptors, corrupt-descriptor rejection, UTF-8 names, multi-release selection, JarFile/JarInputStream signature verification, archive/entry comments, directory, explicit CP437 names, default UTF-8 rejection, ZIP64 central directory, ignored Info-ZIP Unicode path/comment extras, tampered signatures and Java-written UTF-8/Shift_JIS/windows-1251 names/comments with UTF-16 payloads passed\n", timeout_ms=240000)
            print("Java JAR acceptance passed: manifest sections, stored/deflated entries, CRC verification and corruption rejection, valid and corrupt data descriptors, UTF-8 filenames, multi-release selection, JarFile/JarInputStream signature verification, archive and entry comments, directory enumeration, explicit CP437 decoding, default UTF-8 rejection, ZIP64 central directory, ignored Info-ZIP Unicode extras, tampered signed-entry rejection and Java-written filename/payload charset combinations")
            return 0
        if args.shutdown_only:
            staged = [("/tmp/JavaShutdownProbe.class", classes / "JavaShutdownProbe.class")]
            output = run_guest(runner, root, module, staged,
                               ["-cp", "/tmp", "JavaShutdownProbe", "exit"],
                               "main-before-exit\nshutdown-hook\n", expected_status=23)
            halted = run_guest(runner, root, module, staged,
                               ["-cp", "/tmp", "JavaShutdownProbe", "halt"],
                               "main-before-halt\n", expected_status=29)
            uncaught = run_guest(runner, root, module, staged,
                                 ["-cp", "/tmp", "JavaShutdownProbe", "uncaught"],
                                 expected_status=1)
            if "expected-uncaught-java-probe" not in uncaught:
                raise RuntimeError(f"uncaught Java exception was not reported: {uncaught!r}")
            if "unexpected-shutdown-hook" in halted:
                raise RuntimeError("Runtime.halt ran a shutdown hook")
            print("Java shutdown acceptance passed: System.exit status/hook, Runtime.halt status, uncaught exception diagnostics")
            return 0
        if args.classloader_unload_only:
            if args.loader_unload is None:
                raise ValueError("--classloader-unload-only requires --loader-unload")
            target = args.loader_unload.resolve() / "java-unload-target.so.wasm"
            if not target.is_file():
                raise ValueError("automatic class-loader unload needs the native target DSO")
            staged = [("/tmp/" + name, classes / name) for name in
                      ("JavaClassLoaderUnloadProbe.class", "JavaClassLoaderUnloadProbe$Loader.class",
                       "JavaUnloadLibraryOwner.class")]
            staged.append(("/tmp/java-unload-target.so.wasm", target))
            raw = args.loader_unload.resolve() / "java-unload-unadapted.so.wasm"
            if not raw.is_file():
                raise ValueError("automatic class-loader unload needs the unadapted negative fixture")
            staged.append(("/tmp/java-unload-unadapted.so.wasm", raw))
            run_guest(runner, root, module, staged, ["-cp", "/tmp", "JavaClassLoaderUnloadProbe", "--reject-unadapted"],
                      "Java class-loader unload: unadapted rejected, two loaders collected, JNI_OnUnload twice, yielding destructors twice, reload value 73\n",
                      timeout_ms=180000)
            print("Java automatic class-loader unload passed: JNI_OnUnload and yielding C++ teardown twice")
            return 0
        if args.loader_unload_only:
            directory = args.loader_unload.resolve() if args.loader_unload else None
            if directory is None or not all((directory / name).is_file() for name in
                    ("java-jni-unload.so.wasm", "java-unload-target.so.wasm")):
                raise ValueError("--loader-unload-only requires the controller and target fixture DSOs")
            staged = [("/tmp/JavaLoaderUnloadProbe.class", classes / "JavaLoaderUnloadProbe.class"),
                      ("/tmp/java-jni-unload.so.wasm", directory / "java-jni-unload.so.wasm"),
                      ("/tmp/java-unload-target.so.wasm", directory / "java-unload-target.so.wasm")]
            if args.loader_dependencies:
                staged.append(("/usr/lib/waste/shared-v1/java-unload-provider.so.wasm",
                               directory / "java-unload-provider.so.wasm"))
            run_guest(runner, root, module, staged,
                      ["-cp", "/tmp", "JavaLoaderUnloadProbe"] +
                      (["dependency"] if args.loader_dependencies else []),
                      "Java resumable " + ("dependency " if args.loader_dependencies else "") +
                      "native unload: destructor once, concurrent reopen, stale handle rejected, fresh value 73\n")
            print("Java JNI unload acceptance passed: yielding destructor, reopen, stale handle and fresh state")
            return 0
        if args.external_jni_only:
            if args.external_jni is None or not args.external_jni.is_file():
                raise ValueError("--external-jni-only requires an existing --external-jni .so.wasm")
            for entry, parameters, results in [
                    ("handles", [127, 127, 127], [127]),
                    ("nested", [127, 127, 127], [127]),
                    ("nativeParked", [127, 127], [127]),
                    ("releaseNative", [127, 127], [])]:
                if inspect(args.external_jni)["exports"].get("Java_JavaJniBlockedGcProbe_" + entry) != {
                        "params": parameters, "results": results}:
                    raise ValueError("external JNI handle-table probe lacks its exact Wasm signature: " + entry)
            run_guest(runner, root, module,
                      [("/tmp/JavaExternalJniProbe.class",
                        classes / "JavaExternalJniProbe.class"),
                       ("/tmp/JavaJniBlockedGcProbe.class",
                        classes / "JavaJniBlockedGcProbe.class"),
                       ("/tmp/java-external-jni.so.wasm", args.external_jni.resolve())],
                      ["-cp", "/tmp", "JavaExternalJniProbe"],
                      "Java concurrent external guest JNI: 73\n")
            run_guest(runner, root, module,
                      [("/tmp/JavaExternalJniProbe.class", classes / "JavaExternalJniProbe.class"),
                       ("/tmp/java-external-jni.so.wasm", args.external_jni.resolve())],
                      ["-cp", "/tmp", "JavaExternalJniProbe", "yield"],
                      "Java yielding library constructor: peer blocked, initializer once, JNI 73\n")
            dependent = args.external_jni.resolve().parent / "java-dependent-jni.so.wasm"
            provider = args.external_jni.resolve().parent / "java-loader-provider.so.wasm"
            if not dependent.is_file() or not provider.is_file():
                raise ValueError("external JNI acceptance needs the dependent and provider fixture DSOs")
            run_guest(runner, root, module,
                      [("/tmp/JavaExternalJniProbe.class", classes / "JavaExternalJniProbe.class"),
                       ("/tmp/java-dependent-jni.so.wasm", dependent),
                       ("/usr/lib/waste/shared-v1/java-loader-provider.so.wasm", provider)],
                      ["-cp", "/tmp", "JavaExternalJniProbe", "dependency-yield"],
                      "Java yielding dependency constructor: peer blocked, provider once, parent once, JNI 73\n")
            run_guest(runner, root, module,
                      [("/tmp/JavaJniBlockedGcProbe.class",
                        classes / "JavaJniBlockedGcProbe.class"),
                       ("/tmp/java-external-jni.so.wasm", args.external_jni.resolve())],
                      ["-cp", "/tmp", "JavaJniBlockedGcProbe"],
                      "Java JNI blocked-call GC: object retained\n", timeout_ms=120000)
            run_guest(runner, root, module,
                      [("/tmp/JavaJniBlockedGcProbe.class", classes / "JavaJniBlockedGcProbe.class"),
                       ("/tmp/java-external-jni.so.wasm", args.external_jni.resolve())],
                      ["-Xmx16m", "-cp", "/tmp", "JavaJniBlockedGcProbe", "handles"],
                      "Java JNI handle-table GC: 3 workers, 576 objects, Java/native safepoints, exceptions and 9 null checks verified\n",
                      timeout_ms=180000)
            scope = args.external_jni.resolve().parent / "java-scope-jni.so.wasm"
            if any(name.startswith("Java_") for name in inspect(scope)["exports"]):
                raise ValueError("dependency-scope parent must export no JNI methods")
            for name in ["Java_JavaExternalJniProbe_value", "Java_JavaExternalJniProbe_constructorRuns"]:
                if inspect(provider)["exports"].get(name) != {"params": [127, 127], "results": [127]}:
                    raise ValueError("dependency-scope provider lacks the exact JNI ABI: " + name)
            run_guest(runner, root, module,
                      [("/tmp/JavaExternalJniProbe.class", classes / "JavaExternalJniProbe.class"),
                       ("/tmp/java-scope-jni.so.wasm", scope),
                       ("/usr/lib/waste/shared-v1/java-loader-provider.so.wasm", provider)],
                      ["-cp", "/tmp", "JavaExternalJniProbe", "dependency-scope"],
                      "Java dependency-scoped JNI: provider method 73, constructor once\n")
            print("Java external JNI acceptance passed: guest DSO load, yielding direct/dependency constructors and parked peer, dependency-scoped JNI methods, blocked-call roots and concurrent nested JNI handle-table GC")
            return 0
        if args.stack_metrics_only:
            output = run_guest(runner, root, module, [], ["-version"], timeout_ms=120000,
                               guest_env=["WASTE_STACK_METRICS=1"])
            samples = [
                {"tid": int(match[1]), "stack_span_bytes": int(match[2]),
                 "observed_depth_bytes": int(match[3])}
                for match in re.finditer(
                    r"WASTE_JAVA_STACK tid=(\d+) span=(\d+) observed=(\d+) ", output)
            ]
            if not samples:
                raise RuntimeError("Java startup exited without a WASTE_JAVA_STACK sample")
            report = {"phase": "java-version-startup", "samples": samples,
                      "measurement": "Deepest stack pointer sampled by HotSpot WASTE stack queries"}
            result_path = build / "stack-usage-startup.json"
            result_path.write_text(json.dumps(report, indent=2) + "\n")
            print(f"Java startup stack sample passed: {len(samples)} threads, "
                  f"maximum observed depth "
                  f"{max(sample['observed_depth_bytes'] for sample in samples)} bytes; "
                  f"report {result_path}")
            return 0
        if args.classloader_only:
            run_guest(runner, root, module,
                      [(f"/tmp/{name}.class", classes / f"{name}.class")
                       for name in ("JavaClassLoaderRaceProbe",
                                    "JavaClassLoaderRaceProbe$Loader",
                                    "JavaClassLoaderRaceTarget")],
                      ["-cp", "/tmp", "JavaClassLoaderRaceProbe"],
                      "Java class-loader race: 12 threads, initializer once\n",
                      timeout_ms=300000)
            print("Java class-loader acceptance passed: concurrent first load and one-time "
                  "class initialization across 12 threads")
            return 0
        if args.thread_semantics_only:
            run_guest(runner, root, module,
                      [(f"/tmp/JavaThreadSemanticsProbe${name}.class",
                        classes / f"JavaThreadSemanticsProbe${name}.class")
                       for name in ("MonitorWorker", "Parker", "InterruptibleSleeper")] +
                      [("/tmp/JavaThreadSemanticsProbe.class",
                        classes / "JavaThreadSemanticsProbe.class")],
                      ["-cp", "/tmp", "JavaThreadSemanticsProbe"],
                      "Java thread semantics: wait/notify, volatile/atomic publication, "
                      "park/unpark, interruption, interpreted stack walking, stack overflow, "
                      "exceptions and reflection passed\n")
            print("Java thread semantics and StackOverflowError acceptance passed")
            return 0

        simple = classes / "HelloSimple.class"
        resources = build / "JavaResourceProbe.jar"
        manifest = b"Manifest-Version: 1.0\r\nMain-Class: JavaResourceProbe\r\n\r\n"
        with zipfile.ZipFile(resources, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("META-INF/MANIFEST.MF", manifest)
            archive.write(classes / "JavaResourceProbe.class", "JavaResourceProbe.class")
            archive.writestr("greeting.txt", "resource from Java\n")

        run_guest(runner, root, module, [], ["-version"])
        run_guest(runner, root, module,
                  [("/tmp/HelloSimple.class", simple)],
                  ["-cp", "/tmp", "HelloSimple"], "hello from Java\n")
        run_guest(runner, root, module,
                  [("/tmp/JavaResourceProbe.jar", resources)],
                  ["-jar", "/tmp/JavaResourceProbe.jar"], "resource from Java\n")
        run_guest(runner, root, module,
                  [("/tmp/JavaFilesProbe.class", classes / "JavaFilesProbe.class")],
                  ["-cp", "/tmp", "JavaFilesProbe"], "file I/O from Java\n")
        run_guest(runner, root, module,
                  [("/tmp/JavaThreadsProbe.class", classes / "JavaThreadsProbe.class"),
                   ("/tmp/JavaThreadsProbe$1.class", classes / "JavaThreadsProbe$1.class")],
                  ["-cp", "/tmp", "JavaThreadsProbe"],
                  "Java threads and monitors: 4\n")
        run_guest(runner, root, module,
                  [(f"/tmp/JavaThreadSemanticsProbe${name}.class",
                    classes / f"JavaThreadSemanticsProbe${name}.class")
                   for name in ("MonitorWorker", "Parker", "InterruptibleSleeper")] +
                  [("/tmp/JavaThreadSemanticsProbe.class",
                    classes / "JavaThreadSemanticsProbe.class")],
                  ["-cp", "/tmp", "JavaThreadSemanticsProbe"],
                  "Java thread semantics: wait/notify, volatile/atomic publication, "
                  "park/unpark, interruption, interpreted stack walking, stack overflow, "
                  "exceptions and reflection passed\n")
        run_guest(runner, root, module,
                  [(f"/tmp/{name}.class", classes / f"{name}.class")
                   for name in ("JavaClassLoaderRaceProbe",
                                "JavaClassLoaderRaceProbe$Loader",
                                "JavaClassLoaderRaceTarget")],
                  ["-cp", "/tmp", "JavaClassLoaderRaceProbe"],
                  "Java class-loader race: 12 threads, initializer once\n",
                  timeout_ms=300000)
        run_guest(runner, root, module,
                  [("/tmp/JavaLambdaProbe.class", classes / "JavaLambdaProbe.class")],
                  ["-cp", "/tmp", "JavaLambdaProbe"],
                  "Java lambda and streams: waste/java\n")
        run_guest(runner, root, module,
                  [("/tmp/JavaProcessBuilderProbe.class",
                    classes / "JavaProcessBuilderProbe.class")],
                  ["-cp", "/tmp", "JavaProcessBuilderProbe"],
                  "Java ProcessBuilder and pipe: child output\n")
        graphviz_output = run_guest(runner, root, module,
                  [("/tmp/JavaGraphvizProcessProbe.class",
                    classes / "JavaGraphvizProcessProbe.class")],
                  ["-cp", "/tmp", "JavaGraphvizProcessProbe"],
                  # The dedicated graphviz-only path validates the large-output count.
                  timeout_ms=120000)
        check_graphviz_output(graphviz_output)
        run_guest(runner, root, module,
                  [("/tmp/JavaGcPressureProbe.class",
                    classes / "JavaGcPressureProbe.class")],
                  ["-Xms4m", "-Xmx16m", "-cp", "/tmp", "JavaGcPressureProbe"],
                  "Java GC pressure: weak reference cleared, 16 live roots preserved, "
                  "83886080 bytes allocated\n", timeout_ms=300000)
        check_file_heap(runner, root, module, classes)
        check_mapped_buffers(runner, root, module, classes)
        check_native_faults(runner, root, module, classes, args.fault_library,
                            build / "fault-native-results.json")
        run_guest(runner, root, module,
                  [("/tmp/JavaGcThreadProbe.class",
                    classes / "JavaGcThreadProbe.class"),
                   ("/tmp/JavaGcThreadProbe$Worker.class",
                    classes / "JavaGcThreadProbe$Worker.class"),
                   ("/tmp/JavaGcThreadProbe$SleepWorker.class",
                    classes / "JavaGcThreadProbe$SleepWorker.class"),
                   ("/tmp/JavaGcThreadProbe$RunnableWorker.class",
                    classes / "JavaGcThreadProbe$RunnableWorker.class")],
                  ["-Xms4m", "-Xmx16m", "-cp", "/tmp", "JavaGcThreadProbe"],
                  "Java GC safepoint: 4 parked roots, runnable root and sleeping VM-transition root preserved, "
                  "83886080 bytes allocated\n", timeout_ms=300000)
        run_guest(runner, root, module,
                  [(f"/tmp/{name}.class", classes / f"{name}.class")
                   for name in ("JavaStreamEncodingProbe",
                                "JavaStreamEncodingProbe$1", "JavaStreamEncodingProbe$2")],
                  ["-Xmx64m", "-cp", "/tmp", "JavaStreamEncodingProbe", "--provider-inventory"],
                  "Java charset inventory SHA-256: " + CHARSET_INVENTORY_SHA256 + "\n" + "Java streams and encodings: mark/reset, data streams, incremental/stateful streams, UTF-8/UTF-16, ASCII, ISO-8859-1/2/15, Windows-1251/1252, KOI8-R, Shift_JIS, GBK/GB18030, EUC-JP/EUC-KR, ISO-2022-JP, Big5, IBM037 and 173 charset providers passed\n", timeout_ms=300000)
        archive = build / "JavaArchiveProbe.jar"
        descriptor_archive = build / "JavaArchiveDescriptorProbe.jar"
        corrupt_descriptor_archive = build / "JavaArchiveCorruptDescriptorProbe.jar"
        cp437_archive = build / "JavaArchiveCp437Probe.zip"
        signed_archive = build / "JavaArchiveSignedProbe.jar"
        zip64_archive = build / "JavaArchiveZip64Probe.jar"
        corrupt_archive = build / "JavaArchiveCorruptCrcProbe.jar"
        unicode_extra_archive = build / "JavaArchiveUnicodeExtraProbe.zip"
        bad_unicode_extra_archive = build / "JavaArchiveBadUnicodeExtraProbe.zip"
        make_archive(archive, include_legacy_name=False)
        make_descriptor_archive(descriptor_archive)
        make_corrupt_descriptor_archive(descriptor_archive, corrupt_descriptor_archive)
        make_cp437_archive(cp437_archive)
        make_zip64_archive(zip64_archive, archive)
        make_crc_corrupt_archive(archive, corrupt_archive)
        make_unicode_extra_archive(unicode_extra_archive)
        make_unicode_extra_archive(bad_unicode_extra_archive, corrupt_crc=True)
        shutil.copyfile(archive, signed_archive)
        sign_archive(signed_archive, build / "JavaArchiveSigning.p12")
        bad_signed = build / "JavaArchiveBadSignatureProbe.jar"
        make_crc_corrupt_archive(signed_archive, bad_signed)
        run_guest(runner, root, module,
                  [("/tmp/JavaArchiveProbe.class", classes / "JavaArchiveProbe.class"),
                   ("/tmp/JavaArchiveProbe.jar", archive),
                   ("/tmp/JavaArchiveDescriptorProbe.jar", descriptor_archive),
                   ("/tmp/JavaArchiveCorruptDescriptorProbe.jar",
                    corrupt_descriptor_archive),
                   ("/tmp/JavaArchiveCp437Probe.zip", cp437_archive),
                   ("/tmp/JavaArchiveSignedProbe.jar", signed_archive),
                   ("/tmp/JavaArchiveZip64Probe.jar", zip64_archive),
                   ("/tmp/JavaArchiveCorruptCrcProbe.jar", corrupt_archive),
                   ("/tmp/JavaArchiveUnicodeExtraProbe.zip", unicode_extra_archive),
                   ("/tmp/JavaArchiveBadUnicodeExtraProbe.zip",
                    bad_unicode_extra_archive),
                   ("/tmp/JavaArchiveBadSignatureProbe.jar", bad_signed)],
                  ["-cp", "/tmp", "JavaArchiveProbe", "/tmp/JavaArchiveProbe.jar",
                   "/tmp/JavaArchiveDescriptorProbe.jar", "/tmp/JavaArchiveSignedProbe.jar",
                   "/tmp/JavaArchiveCp437Probe.zip", "/tmp/JavaArchiveZip64Probe.jar",
                   "/tmp/JavaArchiveCorruptCrcProbe.jar",
                   "/tmp/JavaArchiveCorruptDescriptorProbe.jar",
                   "/tmp/JavaArchiveUnicodeExtraProbe.zip",
                   "/tmp/JavaArchiveBadUnicodeExtraProbe.zip",
                   "/tmp/JavaArchiveBadSignatureProbe.jar"],
                  "Java JAR streams: manifest sections, stored/deflated entries, CRC, corrupt-CRC rejection, data descriptors, corrupt-descriptor rejection, UTF-8 names, multi-release selection, JarFile/JarInputStream signature verification, archive/entry comments, directory, explicit CP437 names, default UTF-8 rejection, ZIP64 central directory, ignored Info-ZIP Unicode path/comment extras, tampered signatures and Java-written UTF-8/Shift_JIS/windows-1251 names/comments with UTF-16 payloads passed\n", timeout_ms=240000)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Java runtime acceptance failed: {error}\n")
    print("Java runtime acceptance passed: version, class, resource JAR, JarFile/JarInputStream, file I/O, stream/charset behavior, thread semantics, class-loader race, lambdas, ProcessBuilder, stderr, child termination, Graphviz pipes and constrained-heap GC roots across parked, runnable and sleeping workers")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
