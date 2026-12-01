#!/usr/bin/env python3
"""Audit fatal Java outcomes, recovery receipts and exercised artifact identity."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

REPO = Path(__file__).resolve().parents[3]


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(path: Path) -> dict:
    return json.loads(path.read_text())


def require(condition: bool, message: str) -> None:
    if not condition:
        raise ValueError(message)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/java")
    parser.add_argument("--package", type=Path, default=REPO / "build/html-rt/embedding-java")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", type=Path, default=REPO / "build/engine/toolchain/usr/bin/wasm-ld")
    args = parser.parse_args()
    build = args.build_dir.resolve(strict=True)
    require(build.is_relative_to(REPO / "build") and build != REPO / "build",
            "Audit outputs must be below repository build/")
    package = args.package.resolve(strict=True)
    logs = REPO / "build/engine/logs"
    engine = package / "wasm.wasm"
    manifest = read(package / "manifest.json")
    launcher = REPO / "src/vfs/usr/bin/java"
    library = build / "external-jni/java-external-jni-fault.so.wasm"
    classes = build / "runtime-tests/classes"
    names = ["JavaExternalJniFaultProbe", "JavaHostFailureProbe", "JavaMemoryLimitProbe",
             "JavaOutputLimitProbe", "JavaThreadLimitProbe", "JavaTimeoutProbe"]
    check_sources = [REPO / "src/html-rt/test/java-fault-containment-probe.mjs",
                     REPO / "src/html-rt/test/java-command-session.mjs",
                     REPO / "src/html-rt/test/embedding-browser.cjs"]
    test_sources = [REPO / f"src/vfs/root/test/aux/java/{name}.java" for name in names]
    test_sources.append(REPO / "src/engine/test/java-runtime/external-jni-fault.c")
    inputs = [engine, package / "manifest.json", library,
              *(classes / (name + ".class") for name in names), *check_sources, *test_sources]
    reports = {}
    for kind in ("command", "browser"):
        path = logs / f"embedding-java-fault-containment-{kind}-results.json"
        require(path.stat().st_mtime_ns >= max(p.stat().st_mtime_ns for p in inputs),
                f"{kind} receipt predates current test/engine inputs")
        report = read(path)
        require(report["cases"] == 20 and len(report["reports"]) == 20,
                f"Incomplete {kind} containment matrix")
        require(all(item["recovered"]["outcome"] == "exited" and
                    item["recovered"]["exitCode"] == 0 and
                    item["recovered"]["resources"]["threadsPeak"] == 9 and
                    'openjdk version "21.' in item["recovered"]["output"]
                    for item in report["reports"]), f"{kind} Java recovery failed")
        reports[kind] = report
    require(all(url.startswith(("file:", "blob:")) for url in reports["browser"]["requests"]),
            "Browser issued external requests")
    expected = ["unreachable", "protected-read", "protected-write", "unmapped-read",
                "truncated-file", "stack-guard", "stack-bounds", "integer-divide",
                "indirect-call", "abort", "jni-fatal-error", "filesystem", "instructions",
                "processes", "memory", "threads", "output", "java-heap-oom",
                "heap-file-initialization", "deadline"]
    for kind, report in reports.items():
        require([item["name"] for item in report["reports"]] == expected,
                f"{kind} missing or reordered cases")
        for i, item in enumerate(report["reports"]):
            value = item["result"]
            state = "trapped" if i < 9 else "signaled" if i < 11 else (
                "limit" if i < 17 else "timed_out" if i == 19 else "exited")
            signal = 7 if i == 4 else 11 if i in (5, 6) else 6 if i in (9, 10) else None
            require(value["outcome"] == state and value["signal"] == signal,
                    f"{kind} incorrect outcome/signal for {item['name']}")
            if i < 11:
                require(f"before-external-jni-fault {i}\n" in value["output"] and
                        "after-external-jni-fault" not in value["output"] and
                        "unexpected-fatal-shutdown-hook" not in value["output"],
                        f"{kind} fault injection did not reach its boundary")
    for left, right in zip(reports["command"]["reports"], reports["browser"]["reports"]):
        require(all(left["result"][key] == right["result"][key]
                    for key in ("outcome", "exitCode", "signal")), "Consumer outcome disagreement")

    native_path = build / "fault-native-tests/fault-native-results.json"
    native = read(native_path)
    require([item["mode"] for item in native["results"]] == list(range(11)),
            "Native JNI matrix is incomplete")
    require([item["status"] for item in native["results"]] ==
            [127, 127, 127, 127, 135, 139, 139, 127, 127, 134, 134], "Native guest status mismatch")
    require(all("OpenJDK Zero VM" in item["recovered"] for item in native["results"]),
            "Native Java recovery is missing")
    require(native["classes_sha256"] == digest(classes / "JavaExternalJniFaultProbe.class") and
            native["library_sha256"] == digest(library), "Native JNI artifacts changed")
    native_host_path = build / "native-embedding-fault-tests/receipt.json"
    native_host = read(native_host_path)
    require(native_host["same_host_process"] and native_host["fault_modes"] == [4, 10] and
            native_host["recovery_sessions"] == 2, "Native embedding host reuse is unproven")
    require(native_host["runner_sha256"] == digest(Path(native_host["runner"])) and
            native_host["manifest_sha256"] == digest(package / "manifest.json") and
            native_host["class_sha256"] == digest(classes / "JavaExternalJniFaultProbe.class") and
            native_host["library_sha256"] == digest(library), "Native embedding artifacts changed")
    for entry in manifest["resources"]:
        require(entry["sha256"] == digest(package / entry["path"]) ==
                native_host["resources"][entry["guestPath"]], "Native embedding resource changed")
    require(digest(engine) == digest(REPO / "build/html-rt/wasm.wasm"), "Packaged engine is stale")
    require(digest(launcher) == digest(package / "resources/usr/bin/java") ==
            digest(build / "zero/config/jdk/bin/java.wasm"), "Java launchers disagree")

    native_log = REPO / "build/java-fault-reclamation-native.log"
    text = native_log.read_text()
    lifecycle = re.search(r"C-engine thread lifecycle: (\d+) checks, 0 failures", text)
    thread_allocations = re.search(r"Thread allocation failures: [^\n]+, (\d+) checks, 0 failures", text)
    require(lifecycle is not None and
            thread_allocations is not None and int(thread_allocations[1]) > 0 and
            "226 checks, 0 failures" in text and
            "32 checks, 0 failures" in text, "Native lifecycle/ownership gates are missing")
    allocation = re.search(r"embedding allocation failures: (\d+) failure points, (\d+) recovery sessions", text)
    require(allocation is not None and int(allocation[1]) > 0 and allocation[1] == allocation[2],
            "Host allocation failure/reuse gate is missing")
    require("embedding C API:" in text, "Native public-API regression gate is missing")
    before = REPO / "build/java-fault-stopped-library-before.log"
    require(before.read_text().count("FAIL: discarding a stopped process") == 3,
            "Stopped-process reclamation regression was not reproduced")
    thread_path = logs / "embedding-thread-lifecycle-browser-results.json"
    thread = read(thread_path)
    require(thread["status"] == 0 and thread["failures"] == 0 and
            thread["checks"] == int(lifecycle[1]),
            "Browser lifecycle/reclamation gate is missing")
    process_path = logs / "embedding-java-processes-browser-results.json"
    cancel_path = logs / "embedding-java-process-cancel-browser-results.json"
    require(min(process_path.stat().st_mtime_ns, cancel_path.stat().st_mtime_ns) >= engine.stat().st_mtime_ns,
            "ProcessBuilder browser/cancellation receipts predate the current engine")
    process = read(process_path)
    cancel = read(cancel_path)
    require(process["outcome"] == "exited" and process["exitCode"] == 0 and
            process["output"] == "Java ProcessBuilder and pipe: child output\n",
            "ProcessBuilder compatibility failed")
    require(cancel["cancelled"]["outcome"] == "cancelled" and
            cancel["cancelled"]["processesPeak"] >= 2 and
            "Java child is running; parent is waiting" in cancel["cancelled"]["output"] and
            cancel["recovered"]["outcome"] == "exited" and cancel["recovered"]["exitCode"] == 0 and
            'openjdk version "21.' in cancel["recovered"]["output"],
            "Cancellation during child wait or subsequent Java reuse failed")
    process_log = REPO / "build/java-fault-process-compat-native.log"
    require("Java child-process acceptance passed:" in process_log.read_text(),
            "Native ProcessBuilder compatibility gate is missing")
    dso_log = REPO / "build/java-fault-dso-compat-native.log"
    require("C/C++ DSO compiler profile and application CRT passed:" in dso_log.read_text(),
            "Normal C/C++ DSO finalization compatibility gate is missing")
    corpus_log = REPO / "build/java-fault-corpus-audit.log"
    require("PASS test corpus guards:" in corpus_log.read_text(), "Installed corpus audit is missing")

    fresh = build / "fault-audit"
    fresh.mkdir(exist_ok=True)
    fresh_classes = fresh / "classes"
    fresh_classes.mkdir(exist_ok=True)
    boot = os.environ.get("WASTE_JAVA_BOOT_JDK")
    javac = str(Path(boot).expanduser() / "bin/javac") if boot else shutil.which("javac")
    require(javac is not None, "Host javac is required for fixture identity")
    subprocess.run([javac, "--release", "21", "-d", str(fresh_classes),
                    *(str(p) for p in test_sources[:-1])], check=True)
    for name in names:
        require(digest(fresh_classes / (name + ".class")) == digest(classes / (name + ".class")),
                f"Exercised Java fixture is stale: {name}")
    process_source = REPO / "src/vfs/root/test/aux/java/JavaProcessBuilderProbe.java"
    subprocess.run([javac, "--release", "21", "-d", str(fresh_classes), str(process_source)], check=True)
    require(digest(fresh_classes / "JavaProcessBuilderProbe.class") ==
            digest(build / "fault-process-compat-tests/classes/JavaProcessBuilderProbe.class"),
            "Exercised ProcessBuilder fixture is stale")
    obj = fresh / "external-jni-fault.o"
    subprocess.run([args.cc, "--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC", "-matomics",
                    "-mbulk-memory", "-nostdinc", "-nostdlib", "-isystem", str(REPO / "src/vfs/usr/include"),
                    "-isystem", str(REPO / "src/vfs/usr/lib/waste/cc/include"), "-c",
                    str(test_sources[-1]), "-o", str(obj)], check=True)
    env = os.environ.copy()
    tool_lib = args.ld.resolve().parent.parent / "lib"
    if tool_lib.is_dir():
        env["LD_LIBRARY_PATH"] = str(tool_lib) + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    fresh_library = fresh / "java-external-jni-fault.so.wasm"
    subprocess.run([str(args.ld), "--shared", "--shared-memory", "--import-memory", "--import-table",
                    "--max-memory=4294967296", "--allow-undefined", "--export=Java_JavaExternalJniFaultProbe_crash",
                    "--export=Java_JavaExternalJniFaultProbe_fault", str(obj), "-o", str(fresh_library)],
                   check=True, env=env)
    require(digest(fresh_library) == digest(library), "Exercised JNI library is stale")
    sources = test_sources + check_sources + [process_source] + [REPO / name for name in (
        "src/engine/session/session.c", "src/engine/process_driver.c", "src/engine/process.c",
        "src/engine/store.c", "src/engine/include/waste.h", "src/cli-rt/test/embedding.c",
        "src/cli-rt/test/embedding-failures.c", "src/cli-rt/test/java-containment.c",
        "src/engine/test/thread-lifecycle.c", "src/aux/java/test_native_embedding.py",
        "src/aux/java/test_runtime.py", "src/aux/java/zero/dso_profile.py", "src/aux/java/java.mk",
        "src/aux/java/audit_failures.py")]
    artifacts = [engine, launcher, library, REPO / "build/cli-rt/wasm",
                 Path(native_host["runner"]), native_path, native_host_path, native_log,
                 before, thread_path, process_path, cancel_path, process_log, dso_log, corpus_log,
                 build / "dso-profile/report.json",
                 *(logs / f"embedding-java-fault-containment-{kind}-results.json"
                                        for kind in ("command", "browser"))]
    report = {"format": 1, "scope": "Guest fatal faults, handled host allocation/resource failures and fresh Java reuse; arbitrary native host crashes remain outside the in-process contract.",
              "command_cases": 20, "browser_cases": 20, "native_jni_modes": 11,
              "native_same_host_faults": 2, "allocation_failure_points": int(allocation[1]),
              "allocation_recovery_sessions": int(allocation[2]), "browser_lifecycle_checks": thread["checks"],
              "checks_passed": True, "sources": {str(p.relative_to(REPO)): digest(p) for p in sources},
              "artifacts": {str(p.relative_to(REPO)): digest(p) for p in artifacts}}
    (build / "fault-containment-audit-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Java containment audit passed: 20 direct/20 browser cases, 11 native JNI modes, "
          f"2 same-host JVM faults and {allocation[1]} allocation failure/reuse pairs")


if __name__ == "__main__":
    main()
