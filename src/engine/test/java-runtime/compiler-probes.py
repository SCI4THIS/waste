#!/usr/bin/env python3
"""Build Java port ABI/codegen probes and optionally run canonical WAST."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[4]
INPUTS = REPO / "src/vfs/root/test/system/java-runtime"
SDK = REPO / "src/vfs"
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPO / "src/aux/libc/tools"))
from shared_libc import check_imports, rewrite
from wasm_signatures import inspect


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=shutil.which("wasm-ld") or
                        str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    parser.add_argument("--run", action="store_true")
    parser.add_argument("--memory-profiles", action="store_true")
    parser.add_argument("--tls-templates", action="store_true")
    parser.add_argument("--pthreads", action="store_true")
    parser.add_argument("--mutexes", action="store_true")
    parser.add_argument("--conditions", action="store_true")
    parser.add_argument("--semaphores", action="store_true")
    parser.add_argument("--callback-pins", action="store_true")
    parser.add_argument("--thread-finalization", action="store_true")
    parser.add_argument("--keys", action="store_true")
    parser.add_argument("--constructor-keys", action="store_true")
    parser.add_argument("--tls-dtors", action="store_true")
    parser.add_argument("--cleanups", action="store_true")
    parser.add_argument("--once", action="store_true")
    parser.add_argument("--rwlocks", action="store_true")
    parser.add_argument("--scalar-calls", action="store_true")
    parser.add_argument("--signals", action="store_true")
    parser.add_argument("--ffi-dir", type=Path, default=REPO / "build/aux/java/ffi")
    parser.add_argument("--allocator", action="store_true")
    parser.add_argument("--stdio", action="store_true")
    parser.add_argument("--exit-registrations", action="store_true")
    parser.add_argument("--environment", action="store_true")
    parser.add_argument("--libc-state", action="store_true")
    parser.add_argument("--credentials", action="store_true")
    parser.add_argument("--accounts", action="store_true")
    parser.add_argument("--resource-limits", action="store_true")
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("compiler probe outputs must stay beneath repository build/")
    build.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).absolute().is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    commands = []

    def command(label, argv, required=True, **kwargs):
        result = subprocess.run([str(value) for value in argv], cwd=REPO, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, check=False, **kwargs)
        (build / (label + ".log")).write_text(result.stdout)
        commands.append({"name": label, "argv": [str(value) for value in argv],
                         "status": result.returncode, "required": required, "log": label + ".log"})
        if required and result.returncode:
            raise RuntimeError(f"{label}: {result.stdout}")
        return result

    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC",
             "-nostdinc", "-nostdlib", "-isystem", SDK / "usr/include",
             "-isystem", SDK / "usr/lib/waste/cc/include"]
    provider = SDK / "lib/libc.so.wasm"
    report = {"format": 1, "scope": "Typed DSO, atomics, word waits and optional memory-profile/TLS/pthread-lifecycle/mutex/condition/semaphore/callback-lifetime/thread-finalization/pthread-keys/constructor-callbacks/compiler-cxx-tls/pthread-cleanup/pthread-once/pthread-rwlock/scalar-libffi/allocator/stdio/exit-registry/environment/libc-state/credential/account/resource-limit probes; no JVM/dynamic FFI/full pthread conformance claim.",
              "commands": commands, "codegen": {}}
    try:
        for name in ["abi", "callback", "word-wait"]:
            command(name + "-compile", [args.cc, *flags, "-c", INPUTS / (name + ".c"),
                                       "-o", build / (name + ".o")])
        command("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS",
                               "-DWASTE_MAIN_TWO_ARGS", "-c",
                               REPO / "src/aux/libc/waste-crt.c", "-o", build / "crt.o"])
        command("callback-link", [args.ld, "--shared", "--import-memory", "--import-table",
                                  "--export=java_probe_mixed", "--allow-undefined",
                                  build / "callback.o", "-o", build / "callback.raw.wasm"])
        for name in ["abi", "word-wait"]:
            command(name + "-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                             "--experimental-pic", "--unresolved-symbols=import-dynamic",
                             "--export=_start", "--export=main", "--export=__heap_base",
                             "--export=__data_end", "--export=__stack_pointer",
                             "--global-base=327680", "--table-base=1024",
                             build / (name + ".o"), build / "crt.o", "-o", build / (name + ".raw.wasm")])
        for name in ["abi", "callback", "word-wait"]:
            rewrite(build / (name + ".raw.wasm"), provider, build / (name + ".wasm"))
            check_imports([build / (name + ".wasm")], provider)
        report["typed_callback"] = inspect(build / "callback.wasm")

        shared_provider = SDK / "lib/waste/shared-v1/libc.so.wasm"
        if args.memory_profiles or args.tls_templates or args.pthreads or args.mutexes or args.conditions or args.semaphores or args.callback_pins or args.thread_finalization or args.keys or args.constructor_keys or args.tls_dtors or args.cleanups or args.once or args.rwlocks or args.scalar_calls or args.signals or args.allocator or args.stdio or args.exit_registrations or args.environment or args.libc_state or args.credentials or args.accounts or args.resource_limits:
            command("shared-crt-compile", [args.cc, *flags, "-matomics", "-mbulk-memory",
                "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-DWASTE_SHARED_MEMORY_V1", "-c",
                REPO / "src/aux/libc/waste-crt.c", "-o", build / "shared-crt.o"])
        if args.exit_registrations:
            command("shared-dso-crt-compile", [args.cc, *flags, "-matomics", "-mbulk-memory", "-c",
                REPO / "src/aux/libc/waste-dso-crt.c", "-o", build / "shared-dso-crt.o"])
        if args.signals:
            unavailable = command("legacy-signals-declaration", [args.cc, *flags, "-c",
                INPUTS / "pthread-signals-boundary.c", "-o", build / "legacy-signals.o"], required=False)
            if not unavailable.returncode or "is unavailable: Pthread lifecycle requires the shared-v1 guest profile" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject threaded signal operations")
            command("shared-signals-declaration", [args.cc, *flags, "-DWASTE_SHARED_MEMORY_V1", "-c",
                INPUTS / "pthread-signals-boundary.c", "-o", build / "shared-signals.o"])
            required = {"pthread_kill", "pthread_sigmask", "sigwait", "sigwaitinfo", "sigtimedwait"}
            if required - inspect(shared_provider)["exports"].keys() or required & inspect(provider)["exports"].keys():
                raise RuntimeError("thread signal exports do not match provider profiles")
        if args.scalar_calls:
            if not (args.ffi_dir / "libffi.a").is_file():
                raise RuntimeError("build the private Zero libffi dependency with make -C src/aux java-ffi")
            parameters = ",".join(f"int32_t p{i} __attribute__((unused))" for i in range(257))
            values = ",".join(f"values[{i}]" for i in range(257))
            (build / "scalar-max.h").write_text(
                "/* Generated maximum JNI scalar signature. */\n"
                f"__attribute__((noinline)) static int32_t scalar_max257({parameters}){{return p0+p128+p256;}}\n"
                f"static int32_t scalar_typed_max(const int32_t *values){{return scalar_max257({values});}}\n")
            (build / "scalar-oversized-max.h").write_text(
                "/* Generated negative-control signature, kept public to prevent argument elimination. */\n"
                "__attribute__((noinline)) int32_t scalar_max258(" + ",".join(f"int32_t p{i} __attribute__((unused))" for i in range(258)) + "){return p0+p257;}\n"
                "static int32_t scalar_typed_oversized(const int32_t *values){return scalar_max258(" + ",".join(f"values[{i}]" for i in range(258)) + ");}\n")
        if args.rwlocks:
            unavailable = command("legacy-rwlock-declaration", [args.cc, *flags, "-c",
                INPUTS / "pthread-rwlock-boundary.c", "-o", build / "legacy-rwlock.o"], required=False)
            if not unavailable.returncode or "is unavailable: Read/write locks require the shared-v1 guest profile" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject read/write locks")
            required = {"pthread_rwlock_" + suffix for suffix in ["init", "destroy", "rdlock", "wrlock", "tryrdlock", "trywrlock", "timedrdlock", "timedwrlock", "unlock"]}
            required |= {"pthread_rwlockattr_" + suffix for suffix in ["init", "destroy", "getpshared", "setpshared"]}
            if required - inspect(shared_provider)["exports"].keys() or required & inspect(provider)["exports"].keys():
                raise RuntimeError("read/write locks must be provided only by shared-v1 libc")
        if args.once:
            unavailable = command("legacy-once-declaration", [args.cc, *flags, "-c",
                INPUTS / "pthread-once-boundary.c", "-o", build / "legacy-once.o"], required=False)
            if not unavailable.returncode or "is unavailable: Pthread once requires the shared-v1 guest profile" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject pthread_once")
            if "pthread_once" not in inspect(shared_provider)["exports"] or "pthread_once" in inspect(provider)["exports"]:
                raise RuntimeError("pthread_once must be provided only by shared-v1 libc")
            unavailable = command("legacy-atfork-declaration", [args.cc, *flags, "-c",
                INPUTS / "pthread-atfork-boundary.c", "-o", build / "legacy-atfork.o"], required=False)
            if not unavailable.returncode or "'pthread_atfork' is unavailable: pthread_atfork requires the shared-v1 guest profile" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject pthread_atfork")
            command("shared-atfork-declaration", [args.cc, *flags, "-DWASTE_SHARED_MEMORY_V1", "-c",
                INPUTS / "pthread-atfork-boundary.c", "-o", build / "shared-atfork.o"])
            if "pthread_atfork" not in inspect(shared_provider)["exports"] or "pthread_atfork" in inspect(provider)["exports"]:
                raise RuntimeError("pthread_atfork must be provided only by shared-v1 libc")
        if args.tls_dtors:
            required = {"__cxa_thread_atexit", "__cxa_thread_atexit_impl"}
            if required - inspect(shared_provider)["exports"].keys() or required & inspect(provider)["exports"].keys():
                raise RuntimeError("C++ TLS destructor ABI must be available only in shared-v1 libc")
        if args.cleanups:
            unavailable = command("legacy-cleanup-declaration", [args.cc, *flags, "-c",
                INPUTS / "pthread-cleanup-boundary.c", "-o", build / "legacy-cleanup.o"], required=False)
            if not unavailable.returncode or "is unavailable: Pthread cleanup handlers require the shared-v1 guest profile" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject cleanup macros")
            required = {"__waste_cleanup_push", "__waste_cleanup_pop"}
            if required - inspect(shared_provider)["exports"].keys() or required & inspect(provider)["exports"].keys():
                raise RuntimeError("cleanup helpers must be available only in shared-v1 libc")
        if args.memory_profiles:
            report["memory_profiles"] = {}
            unavailable = command("legacy-key-declaration", [args.cc, *flags,
                "-c", INPUTS / "pthread-key-boundary.c", "-o", build / "legacy-key.o"], required=False)
            if not unavailable.returncode or "is unavailable: Pthread keys require the shared-v1 guest profile" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject pthread key declarations")
            command("shared-key-declaration", [args.cc, *flags, "-matomics", "-mbulk-memory",
                "-DWASTE_SHARED_MEMORY_V1", "-c", INPUTS / "pthread-key-boundary.c", "-o", build / "shared-key.o"])
            unavailable = command("legacy-semaphore-declaration", [args.cc, *flags,
                "-c", INPUTS / "semaphore-boundary.c", "-o", build / "legacy-semaphore.o"], required=False)
            if not unavailable.returncode or "is unavailable: Semaphores require shared-v1" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject semaphore declarations")
            command("shared-semaphore-declaration", [args.cc, *flags, "-matomics", "-mbulk-memory",
                "-DWASTE_SHARED_MEMORY_V1", "-c", INPUTS / "semaphore-boundary.c",
                "-o", build / "shared-semaphore.o"])
            unavailable = command("named-semaphore-declaration", [args.cc, *flags,
                "-DWASTE_SHARED_MEMORY_V1", "-c", INPUTS / "semaphore-named-unavailable.c",
                "-o", build / "named-semaphore.o"], required=False)
            if not unavailable.returncode or "is unavailable: Named semaphores have no WASTE runtime provider" not in unavailable.stdout:
                raise RuntimeError("named semaphore declarations must remain unavailable")
            if {"sem_"+name for name in ["init","destroy","post","wait","trywait","timedwait","getvalue"]} - inspect(shared_provider)["exports"].keys():
                raise RuntimeError("shared libc must export the real semaphore API")
            command("legacy-mutex-declaration", [args.cc, *flags, "-c", INPUTS / "mutex-unavailable.c",
                "-o", build / "legacy-mutex.o"])
            command("shared-mutex-declaration", [args.cc, *flags, "-matomics", "-mbulk-memory",
                "-DWASTE_SHARED_MEMORY_V1", "-c", INPUTS / "mutex-unavailable.c",
                "-o", build / "shared-mutex.o"])
            unavailable = command("legacy-condition-declaration", [args.cc, *flags,
                "-c", INPUTS / "condition-unavailable.c", "-o", build / "legacy-condition.o"], required=False)
            if not unavailable.returncode or (
                    "is unavailable: Condition variables require shared-v1" not in unavailable.stdout):
                raise RuntimeError("legacy profile must reject shared-v1 condition declarations")
            command("shared-condition-declaration", [args.cc, *flags, "-matomics", "-mbulk-memory",
                "-DWASTE_SHARED_MEMORY_V1", "-c", INPUTS / "condition-unavailable.c",
                "-o", build / "shared-condition.o"])
            required = {"pthread_mutex_init", "pthread_mutex_destroy", "pthread_mutex_lock",
                        "pthread_mutex_unlock", "pthread_mutex_trylock", "pthread_mutex_timedlock",
                        "pthread_mutexattr_init", "pthread_mutexattr_destroy", "pthread_mutexattr_settype",
                        "pthread_mutexattr_gettype"}
            required.update({"pthread_cond_"+name for name in ["init","destroy","signal","broadcast","wait","timedwait"]})
            required.update({"pthread_condattr_"+name for name in ["init","destroy","setclock","getclock","setpshared","getpshared"]})
            if required - inspect(shared_provider)["exports"].keys():
                raise RuntimeError("shared libc must export the real mutex/condition API")
            unavailable = command("legacy-stdio-lock-declaration", [args.cc, *flags,
                "-c", INPUTS / "stdio-lock-boundary.c", "-o", build / "legacy-stdio-lock.o"], required=False)
            if not unavailable.returncode or "is unavailable: Stream locking requires" not in unavailable.stdout:
                raise RuntimeError("legacy profile must reject shared stream locking")
            command("shared-stdio-lock-declaration", [args.cc, *flags, "-DWASTE_SHARED_MEMORY_V1",
                "-c", INPUTS / "stdio-lock-boundary.c", "-o", build / "shared-stdio-lock.o"])
            if {"flockfile", "ftrylockfile", "funlockfile"} - inspect(shared_provider)["exports"].keys():
                raise RuntimeError("shared libc must export stream locking")
            for profile, extra, library in [
                    ("legacy", [], provider),
                    ("shared", ["-matomics", "-mbulk-memory", "-DWASTE_SHARED_MEMORY_V1"], shared_provider)]:
                prefix = "profile-" + profile
                command(prefix + "-compile", [args.cc, *flags, *extra, "-DJAVA_PROBE_FOREIGN_DSO",
                    "-c", INPUTS / "abi.c", "-o", build / (prefix + ".o")])
                shared_link = ["--shared-memory", "--max-memory=2147483648"] if profile == "shared" else []
                command(prefix + "-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                    "--experimental-pic", "--unresolved-symbols=import-dynamic", *shared_link,
                    "--export=_start", "--export=main", "--export=__heap_base", "--export=__data_end",
                    "--export=__stack_pointer", "--global-base=327680", "--table-base=1024",
                    build / (prefix + ".o"), build / ("shared-crt.o" if profile == "shared" else "crt.o"),
                    "-o", build / (prefix + ".raw.wasm")])
                rewrite(build / (prefix + ".raw.wasm"), library, build / (prefix + ".wasm"))
                check_imports([build / (prefix + ".wasm")], library)
                report["memory_profiles"][profile] = inspect(build / (prefix + ".wasm"))
            command("shared-callback-compile", [args.cc, *flags, "-std=c++17", "-x", "c++",
                "-fno-exceptions", "-fno-rtti", "-DWASTE_SHARED_MEMORY_V1", "-matomics", "-mbulk-memory",
                "-c", INPUTS / "callback.c", "-o", build / "shared-callback.o"])
            command("shared-callback-link", [args.ld, "--shared", "--import-memory", "--import-table",
                "--shared-memory", "--max-memory=4294967296", "--export=java_probe_mixed", "--allow-undefined",
                build / "shared-callback.o", "-o", build / "shared-callback.raw.wasm"])
            rewrite(build / "shared-callback.raw.wasm", shared_provider, build / "shared-callback.wasm")
            check_imports([build / "shared-callback.wasm"], shared_provider)

        if args.tls_templates:
            tls_flags = [*flags, "-matomics", "-mbulk-memory", "-DWASTE_SHARED_MEMORY_V1",
                         "-ftls-model=local-exec"]
            for name, source, extra in [
                    ("tls-template", "tls-template.c", []),
                    ("tls-template-main", "tls-template-main.c", []),
                    ("tls-template-cxx", "tls-template.c", ["-x", "c++", "-std=c++17",
                                                           "-fno-exceptions", "-fno-rtti"])]:
                command(name + "-compile", [args.cc, *tls_flags, *extra, "-c", INPUTS / source,
                    "-o", build / (name + ".o")])
            exports = ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls",
                       "java_tls_observe", "java_tls_seed", "java_tls_size", "java_tls_align", "java_tls_base"]
            tls_exports = ["--export=" + name for name in exports]
            command("tls-template-root-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                "--experimental-pic", "--unresolved-symbols=import-dynamic", "--shared-memory",
                "--max-memory=2147483648", "--export=_start", "--export=main", "--export=__heap_base",
                "--export=__data_end", "--export=__stack_pointer", "--global-base=327680", "--table-base=1024",
                *tls_exports, build / "tls-template-main.o", build / "tls-template.o", build / "shared-crt.o",
                "-o", build / "tls-template.raw.wasm"])
            command("tls-template-dso-link", [args.ld, "--shared", "--import-memory", "--import-table",
                "--shared-memory", "--max-memory=4294967296", *tls_exports,
                build / "tls-template-cxx.o", "-o", build / "tls-template-dso.raw.wasm"])
            report["tls_templates"] = {}
            for name in ["tls-template", "tls-template-dso"]:
                rewrite(build / (name + ".raw.wasm"), shared_provider, build / (name + ".wasm"))
                check_imports([build / (name + ".wasm")], shared_provider)
                report["tls_templates"][name] = inspect(build / (name + ".wasm"))

        if args.pthreads:
            thread_flags = [*flags, "-matomics", "-mbulk-memory", "-DWASTE_SHARED_MEMORY_V1", "-ftls-model=local-exec"]
            command("pthread-main-compile", [args.cc, *thread_flags, "-c", INPUTS / "pthread-main.c", "-o", build / "pthread-main.o"])
            command("pthread-worker-compile", [args.cc, *thread_flags, "-std=c++17", "-x", "c++",
                "-fno-exceptions", "-fno-rtti", "-c", INPUTS / "pthread-worker.c", "-o", build / "pthread-worker.o"])
            exports = ["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]]
            command("pthread-main-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                "--experimental-pic", "--unresolved-symbols=import-dynamic", "--shared-memory", "--max-memory=2147483648",
                "--export=_start", "--export=main", "--export=__heap_base", "--export=__data_end", "--export=__stack_pointer",
                "--global-base=327680", "--table-base=1024", *exports,
                build / "pthread-main.o", build / "shared-crt.o", "-o", build / "pthread-main.raw.wasm"])
            command("pthread-worker-link", [args.ld, "--shared", "--import-memory", "--import-table", "--shared-memory",
                "--max-memory=4294967296", "--allow-undefined", "--export=java_pthread_worker", *exports,
                build / "pthread-worker.o", "-o", build / "pthread-worker.raw.wasm"])
            for name in ["pthread-main", "pthread-worker"]:
                rewrite(build / (name + ".raw.wasm"), shared_provider, build / (name + ".wasm"))
                check_imports([build / (name + ".wasm")], shared_provider)
        for enabled, prefix, entry in [(args.mutexes, "pthread-mutex", "java_mutex_worker"),
                                       (args.conditions, "pthread-condition", "java_condition_worker"),
                                       (args.semaphores, "pthread-semaphore", "java_semaphore_worker"),
                                       (args.callback_pins, "callback-pin", "java_callback_worker"),
                                       (args.thread_finalization, "thread-finalize", "java_finalize_worker"),
                                       (args.keys, "pthread-key", "java_key_destructor"),
                                       (args.constructor_keys, "constructor-key", "java_ctor_start"),
                                       (args.tls_dtors, "tls-dtor", "java_tls_dtor_start"),
                                       (args.cleanups, "pthread-cleanup", "java_cleanup_start"),
                                       (args.once, "pthread-once", "java_once_worker"),
                                       (args.rwlocks, "pthread-rwlock", "java_rwlock_worker"),
                                       (args.scalar_calls, "scalar-call", "java_scalar_block"),
                                       (args.signals, "pthread-signals", "java_signal_worker"),
                                       (args.allocator, "pthread-allocator", "java_allocator_worker"),
                                       (args.stdio, "pthread-stdio", "java_stdio_worker"),
                                       (args.exit_registrations, "pthread-exit", "java_exit_worker"),
                                       (args.exit_registrations, "pthread-exit-pin", "java_exit_pin_callback"),
                                       (args.environment, "pthread-environment", "java_environment_worker"),
                                       (args.libc_state, "pthread-libc-state", "java_libc_state_worker"),
                                       (args.credentials, "pthread-credentials", "java_credentials_worker"),
                                       (args.accounts, "pthread-accounts", "java_accounts_worker"),
                                       (args.resource_limits, "pthread-rlimit", "java_rlimit_worker")]:
            if not enabled:
                continue
            thread_flags = [*flags, "-matomics", "-mbulk-memory", "-DWASTE_SHARED_MEMORY_V1", "-ftls-model=local-exec"]
            if prefix == "scalar-call":
                thread_flags += ["-I", build, "-I", args.ffi_dir / "include"]
            command(prefix + "-compile", [args.cc, *thread_flags, "-c", INPUTS / (prefix + ".c"),
                "-o", build / (prefix + ".o")])
            command(prefix + "-worker-compile", [args.cc, *thread_flags, "-std=c++17", "-x", "c++",
                "-fno-exceptions", "-fno-rtti", "-c", INPUTS / (prefix + "-worker.c"),
                "-o", build / (prefix + "-worker.o")])
            exports = ["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]]
            command(prefix + "-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                "--experimental-pic", "--unresolved-symbols=import-dynamic", "--shared-memory",
                "--max-memory=" + ("1048576" if prefix in ("pthread-environment", "pthread-libc-state", "pthread-accounts") else "2147483648"),
                "--export=_start", "--export=main", "--export=__heap_base", "--export=__data_end", "--export=__stack_pointer",
                "--global-base=327680", "--table-base=1024", *exports,
                build / (prefix + ".o"), build / "shared-crt.o",
                *([args.ffi_dir / "libffi.a"] if prefix == "scalar-call" else []), "-o", build / (prefix + ".raw.wasm")])
            command(prefix + "-worker-link", [args.ld, "--shared", "--import-memory", "--import-table", "--shared-memory",
                "--max-memory=4294967296", "--allow-undefined", "--export=" + entry,
                *(["--export=java_stdio_reader"] if prefix == "pthread-stdio" else []),
                *(["--export=java_exit_configure"] if prefix == "pthread-exit" else []), *exports,
                *(["--export=java_exit_pin_configure", "--export=__wasm_call_dtors"] if prefix == "pthread-exit-pin" else []),
                *(["--export=__wasm_call_dtors"] if prefix == "pthread-exit" else []),
                *(["--export=java_callback_configure", "--export=__wasm_call_dtors"] if prefix == "callback-pin" else []),
                *(["--export=java_finalize_configure", "--export=java_finalize_set"] if prefix == "thread-finalize" else []),
                *(["--export=java_cleanup_handler", "--export=java_atfork_prepare", "--export=java_atfork_parent", "--export=java_atfork_child"] if prefix == "pthread-cleanup" else []),
                *(["--export=java_once_initialize"] if prefix == "pthread-once" else []),
                *(["--export=" + name for name in ["java_tls_dtor_touch", "java_tls_dtor_storage", "java_tls_dtor_home", "__wasm_call_dtors"]] if prefix == "tls-dtor" else []),
                *(["--export=" + name for name in ["java_ctor_query", "java_ctor_release", "java_ctor_marker", "java_ctor_observer", "__wasm_call_dtors"]] if prefix == "constructor-key" else []),
                build / (prefix + "-worker.o"),
                *([build / "shared-dso-crt.o"] if prefix == "pthread-exit" else []),
                "-o", build / (prefix + "-worker.raw.wasm")])
            for name in [prefix, prefix + "-worker"]:
                rewrite(build / (name + ".raw.wasm"), shared_provider, build / (name + ".wasm"))
                check_imports([build / (name + ".wasm")], shared_provider)
            if prefix == "pthread-cleanup":
                command("pthread-loader-cancel-dso-compile", [args.cc, *thread_flags,
                    "-c", INPUTS / "pthread-loader-cancel-dso.c",
                    "-o", build / "pthread-loader-cancel-dso.o"])
                command("pthread-loader-cancel-dso-link", [args.ld, "--shared", "--import-memory",
                    "--import-table", "--experimental-pic", "--unresolved-symbols=import-dynamic",
                    "--shared-memory", "--max-memory=4294967296", "--export=__wasm_call_ctors",
                    build / "pthread-loader-cancel-dso.o", "-o", build / "pthread-loader-cancel-dso.raw.wasm"])
                rewrite(build / "pthread-loader-cancel-dso.raw.wasm", shared_provider,
                        build / "pthread-loader-cancel-dso.wasm")
                check_imports([build / "pthread-loader-cancel-dso.wasm"], shared_provider)
                command("pthread-loader-dtor-cancel-dso-compile", [args.cc, *thread_flags, "-std=c++17",
                    "-fno-exceptions", "-fno-rtti", "-x", "c++",
                    "-c", INPUTS / "pthread-loader-dtor-cancel-dso.cpp",
                    "-o", build / "pthread-loader-dtor-cancel-dso.o"])
                command("pthread-loader-dtor-cancel-dso-link", [args.ld, "--shared", "--import-memory",
                    "--import-table", "--experimental-pic", "--unresolved-symbols=import-dynamic",
                    "--shared-memory", "--max-memory=4294967296", "--export=__wasm_call_dtors",
                    build / "pthread-loader-dtor-cancel-dso.o",
                    "-o", build / "pthread-loader-dtor-cancel-dso.raw.wasm"])
                rewrite(build / "pthread-loader-dtor-cancel-dso.raw.wasm", shared_provider,
                        build / "pthread-loader-dtor-cancel-dso.wasm")
                check_imports([build / "pthread-loader-dtor-cancel-dso.wasm"], shared_provider)
            if prefix == "scalar-call":
                command("scalar-oversized-compile", [args.cc, *thread_flags, "-c", INPUTS / "scalar-oversized.c",
                    "-o", build / "scalar-oversized.o"])
                command("scalar-oversized-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                    "--experimental-pic", "--unresolved-symbols=import-dynamic", "--shared-memory", "--max-memory=2147483648",
                    "--export=_start", "--export=main", "--export=scalar_max258", "--export=__heap_base",
                    "--export=__data_end", "--export=__stack_pointer", "--global-base=327680", "--table-base=1024", *exports,
                    build / "scalar-oversized.o", build / "shared-crt.o", "-o", build / "scalar-oversized.raw.wasm"])
                rewrite(build / "scalar-oversized.raw.wasm", shared_provider, build / "scalar-oversized.wasm")
                check_imports([build / "scalar-oversized.wasm"], shared_provider)
                oversized_type = inspect(build / "scalar-oversized.wasm")["exports"]["scalar_max258"]
                if len(oversized_type["params"]) != 258:
                    raise RuntimeError("oversized signature was optimized away before engine admission")
                report["scalar_oversized_signature"] = oversized_type

        for enabled, prefix, namespace, cxx in [
                (args.tls_dtors, "tls-dtor", "java-tls-dtor", True),
                (args.cleanups, "pthread-cleanup", "java-cleanup", False)]:
            if not enabled:
                continue
            command(prefix + "-initial-compile", [args.cc, *thread_flags,
                *(["-x", "c++", "-std=c++17", "-fno-exceptions", "-fno-rtti"] if cxx else []),
                "-c", INPUTS / (prefix + "-initial.c"), "-o", build / (prefix + "-initial.o")])
            command(prefix + "-initial-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                "--experimental-pic", "--unresolved-symbols=import-dynamic", "--shared-memory", "--max-memory=2147483648",
                "--export=_start", "--export=main", "--export=__heap_base", "--export=__data_end", "--export=__stack_pointer",
                "--global-base=327680", "--table-base=1024", *exports,
                build / (prefix + "-initial.o"), build / "shared-crt.o", "-o", build / (prefix + "-initial.raw.wasm")])
            rewrite(build / (prefix + "-initial.raw.wasm"), shared_provider, build / (prefix + "-initial.wasm"))
            check_imports([build / (prefix + "-initial.wasm")], shared_provider)
            check_imports([build / (prefix + "-initial.wasm")], build / (prefix + "-worker.wasm"), namespace=namespace)

        if args.constructor_keys:
            command("constructor-leaf-compile", [args.cc, *thread_flags, "-c", INPUTS / "constructor-leaf.c",
                "-o", build / "constructor-leaf.o"])
            command("constructor-leaf-link", [args.ld, "--shared", "--import-memory", "--import-table", "--shared-memory",
                "--max-memory=4294967296", "--allow-undefined", "--export=java_ctor_leaf_marker", "--export=java_ctor_leaf_runs",
                build / "constructor-leaf.o", "-o", build / "constructor-leaf.raw.wasm"])
            rewrite(build / "constructor-leaf.raw.wasm", shared_provider, build / "constructor-leaf.wasm")
            check_imports([build / "constructor-leaf.wasm"], shared_provider)

        if args.keys:
            command("pthread-key-import-compile", [args.cc, *thread_flags, "-c", INPUTS / "pthread-key-import.c",
                "-o", build / "pthread-key-import.o"])
            command("pthread-key-import-link", [args.ld, "--shared", "--import-memory", "--import-table", "--shared-memory",
                "--max-memory=4294967296", "--allow-undefined", "--export=java_key_import_address",
                build / "pthread-key-import.o", "-o", build / "pthread-key-import.raw.wasm"])
            rewrite(build / "pthread-key-import.raw.wasm", shared_provider, build / "pthread-key-import.wasm")
            check_imports([build / "pthread-key-import.wasm"], build / "pthread-key-worker.wasm", namespace="java-keys")

        if args.exit_registrations:
            prefix = "pthread-exit-admission"
            command(prefix + "-compile", [args.cc, *thread_flags, "-c", INPUTS / (prefix + ".c"),
                "-o", build / (prefix + ".o")])
            command(prefix + "-link", [args.ld, "--no-entry", "--import-memory", "--import-table",
                "--experimental-pic", "--unresolved-symbols=import-dynamic", "--shared-memory", "--max-memory=2147483648",
                "--export=_start", "--export=main", "--export=__heap_base", "--export=__data_end", "--export=__stack_pointer",
                "--global-base=327680", "--table-base=1024", *exports,
                build / (prefix + ".o"), build / "shared-crt.o",
                *([args.ffi_dir / "libffi.a"] if prefix == "scalar-call" else []), "-o", build / (prefix + ".raw.wasm")])
            rewrite(build / (prefix + ".raw.wasm"), shared_provider, build / (prefix + ".wasm"))
            check_imports([build / (prefix + ".wasm")], shared_provider)

        for name, source, extra in [
                ("tls-default", "tls.c", []),
                ("tls-native", "tls.c", ["-matomics", "-mbulk-memory", "-ftls-model=local-exec"]),
                ("tls-emulated", "tls.c", ["-matomics", "-mbulk-memory", "-femulated-tls"]),
                ("atomic", "atomic.c", ["-matomics", "-mbulk-memory"])]:
            command(name + "-assembly", [args.cc, *flags, *extra, "-S", INPUTS / source,
                                         "-o", build / (name + ".s")])
            command(name + "-object", [args.cc, *flags, *extra, "-c", INPUTS / source,
                                       "-o", build / (name + ".o")])
            assembly = (build / (name + ".s")).read_text()
            info = {"assembly": name + ".s", "uses_tls_base": "__tls_base" in assembly,
                    "uses_emutls": "__emutls_get_address" in assembly,
                    "uses_atomic_instructions": ".atomic." in assembly}
            if name in {"tls-native", "atomic"}:
                result = command(name + "-link", [args.ld, "--no-entry", "--export-all",
                                  "--shared-memory", "--max-memory=1048576", "--allow-undefined",
                                  build / (name + ".o"), "-o", build / (name + ".wasm")],
                                 required=name == "atomic")
                info["standalone_link_status"] = result.returncode
                info["runtime_support"] = ("atomic artifact linked; execution not requested" if name == "atomic" else
                                           "TLS runtime not implemented; codegen/link evidence only")
                if result.returncode == 0:
                    info["linked_interface"] = inspect(build / (name + ".wasm"))
            if name == "tls-native":
                result = command(name + "-dso-link", [args.ld, "--shared", "--shared-memory",
                                  "--import-memory", "--import-table", "--allow-undefined",
                                  "--export=java_probe_tls_address", "--export=java_probe_tls_next",
                                  build / (name + ".o"), "-o", build / (name + ".so.wasm")],
                                 required=False)
                info["dso_link_status"] = result.returncode
                if result.returncode == 0:
                    info["dso_interface"] = inspect(build / (name + ".so.wasm"))
            report["codegen"][name] = info

        scenario = {
            # 28 canonical observations plus the installed launcher assertion.
            "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 29,
            "exitStatus": 0,
            "files": [
                {"path": "/tmp/java-abi.wasm", "mode": 493, "source": str(build / "abi.wasm")},
                {"path": "/tmp/java-callback.so.wasm", "mode": 420, "source": str(build / "callback.wasm")},
                {"path": "/tmp/java-compiler-abi.wast", "mode": 420,
                 "source": str(INPUTS / "compiler-abi.wast")},
            ],
            "events": [{"after": "# ", "text":
                "/tmp/java-abi.wasm > /tmp/java-abi.bin; "
                "printf '%s\\n' \"$?\" > /tmp/java-abi-status.txt; "
                "/bin/wast --verbose /tmp/java-compiler-abi.wast; exit \"$?\"\n"}],
        }
        atomic_scenario = {
            "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 25,
            "exitStatus": 0,
            "files": [
                {"path": "/tmp/java-atomic.wasm", "mode": 493, "source": str(build / "atomic.wasm")},
                {"path": "/tmp/java-atomic.wast", "mode": 420,
                 "source": str(INPUTS / "atomic-runtime.wast")},
            ],
            "events": [{"after": "# ", "text":
                "/tmp/java-atomic.wasm > /tmp/java-atomic.bin; "
                "printf '%s\\n' \"$?\" > /tmp/java-atomic-status.txt; "
                "/bin/wast --verbose /tmp/java-atomic.wast; exit \"$?\"\n"}],
        }
        word_scenario = {
            "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 17,
            "exitStatus": 0,
            "files": [
                {"path": "/tmp/java-word-wait.wasm", "mode": 493, "source": str(build / "word-wait.wasm")},
                {"path": "/tmp/java-word-wait.wast", "mode": 420,
                 "source": str(INPUTS / "word-wait-runtime.wast")},
            ],
            "events": [{"after": "# ", "text":
                "/tmp/java-word-wait.wasm > /tmp/java-word-wait.bin; "
                "printf '%s\\n' \"$?\" > /tmp/java-word-wait-status.txt; "
                "/bin/wast --verbose /tmp/java-word-wait.wast; exit \"$?\"\n"}],
        }
        scenarios = [("native", "browser.json", scenario),
                     ("atomic-native", "atomic-browser.json", atomic_scenario),
                     ("word-wait-native", "word-wait-browser.json", word_scenario)]
        if args.tls_templates:
            tls_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 124,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-tls.wasm", "mode": 493, "source": str(build / "tls-template.wasm")},
                    {"path": "/tmp/java-tls.so.wasm", "mode": 420, "source": str(build / "tls-template-dso.wasm")},
                    {"path": "/tmp/java-tls.wast", "mode": 420, "source": str(INPUTS / "tls-template-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-tls.wasm > /tmp/java-tls.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-tls-status.txt; "
                    "/bin/wast --verbose /tmp/java-tls.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("tls-template-native", "tls-template-browser.json", tls_scenario))
        if args.pthreads:
            thread_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 136,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-pthread.wasm", "mode": 493, "source": str(build / "pthread-main.wasm")},
                    {"path": "/tmp/java-pthread.so.wasm", "mode": 420, "source": str(build / "pthread-worker.wasm")},
                    {"path": "/tmp/java-pthread.wast", "mode": 420, "source": str(INPUTS / "pthread-runtime.wast")},
                    {"path": "/tmp/java-pthread-abi.wast", "mode": 420, "source": str(INPUTS / "pthread-abi.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-pthread.wasm > /tmp/java-pthread.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-pthread-status.txt; "
                    "status=0; /bin/wast --verbose /tmp/java-pthread.wast || status=$?; "
                    "/bin/wast --verbose /tmp/java-pthread-abi.wast || status=$?; exit \"$status\"\n"}],
            }
            scenarios.append(("pthread-native", "pthread-browser.json", thread_scenario))
        if args.mutexes:
            mutex_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 99,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-mutex.wasm", "mode": 493, "source": str(build / "pthread-mutex.wasm")},
                    {"path": "/tmp/java-mutex.so.wasm", "mode": 420, "source": str(build / "pthread-mutex-worker.wasm")},
                    {"path": "/tmp/java-mutex.wast", "mode": 420, "source": str(INPUTS / "pthread-mutex-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-mutex.wasm > /tmp/java-mutex.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-mutex-status.txt; "
                    "/bin/wast --verbose /tmp/java-mutex.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-mutex-native", "pthread-mutex-browser.json", mutex_scenario))
        if args.allocator:
            allocator_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 67,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-allocator.wasm", "mode": 493, "source": str(build / "pthread-allocator.wasm")},
                    {"path": "/tmp/java-allocator.so.wasm", "mode": 420, "source": str(build / "pthread-allocator-worker.wasm")},
                    {"path": "/tmp/java-allocator.wast", "mode": 420, "source": str(INPUTS / "pthread-allocator-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-allocator.wasm > /tmp/java-allocator.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-allocator-status.txt; "
                    "/bin/wast --verbose /tmp/java-allocator.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-allocator-native", "pthread-allocator-browser.json", allocator_scenario))
        if args.stdio:
            stdio_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 139,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-stdio.wasm", "mode": 493, "source": str(build / "pthread-stdio.wasm")},
                    {"path": "/tmp/java-stdio.so.wasm", "mode": 420, "source": str(build / "pthread-stdio-worker.wasm")},
                    {"path": "/tmp/java-stdio.wast", "mode": 420, "source": str(INPUTS / "pthread-stdio-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-stdio.wasm > /tmp/java-stdio.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-stdio-status.txt; "
                    "/bin/wast --verbose /tmp/java-stdio.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-stdio-native", "pthread-stdio-browser.json", stdio_scenario))
            legacy_paths = ["aux/libc/stdio.wast", "aux/libc/stdio-pushback.wast", "aux/libc/stdio-state.wast",
                            "system/libc/terminal.wast", "system/libc/environment-boundaries.wast"]
            legacy_stdio_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 71,
                "exitStatus": 0, "files": [],
                "events": [{"after": "# ", "text": "status=0; " +
                    "; ".join('/bin/wast --verbose /root/test/' + name + ' || status=$?' for name in legacy_paths) +
                    '; exit "$status"\n'}],
            }
            scenarios.append(("stdio-legacy-native", "legacy-stdio-browser.json", legacy_stdio_scenario))
        if args.exit_registrations:
            exit_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 131,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-exit.wasm", "mode": 493, "source": str(build / "pthread-exit.wasm")},
                    {"path": "/tmp/java-exit.so.wasm", "mode": 420, "source": str(build / "pthread-exit-worker.wasm")},
                    {"path": "/tmp/java-exit.wast", "mode": 420, "source": str(INPUTS / "pthread-exit-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-exit.wasm > /tmp/java-exit.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-exit-status.txt; "
                    "/bin/wast --verbose /tmp/java-exit.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-exit-native", "pthread-exit-browser.json", exit_scenario))
            pin_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 39,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-exit-pin.wasm", "mode": 493,
                     "source": str(build / "pthread-exit-pin.wasm")},
                    {"path": "/tmp/java-exit-pin.so.wasm", "mode": 420,
                     "source": str(build / "pthread-exit-pin-worker.wasm")},
                    {"path": "/tmp/java-exit-pin.wast", "mode": 420,
                     "source": str(INPUTS / "exit-pin-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-exit-pin.wasm > /tmp/java-exit-pin.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-exit-pin-status.txt; "
                    "/bin/wast --verbose /tmp/java-exit-pin.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("exit-pin-native", "exit-pin-browser.json", pin_scenario))
            admission_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 13,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-exit-admission.wasm", "mode": 493,
                     "source": str(build / "pthread-exit-admission.wasm")},
                    {"path": "/tmp/java-exit-admission.wast", "mode": 420,
                     "source": str(INPUTS / "exit-admission-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-exit-admission.wasm > /tmp/java-exit-admission.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-exit-admission-status.txt; "
                    "status=0; /bin/wast --verbose /tmp/java-exit-admission.wast || status=$?; "
                    "/tmp/java-exit-admission.wasm explicit > /tmp/java-exit-admission.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-exit-admission-status.txt; "
                    "/bin/wast --verbose /tmp/java-exit-admission.wast || status=$?; exit \"$status\"\n"}],
            }
            scenarios.append(("exit-admission-native", "exit-admission-browser.json", admission_scenario))
            legacy_exit_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 22,
                "exitStatus": 0, "files": [],
                "events": [{"after": "# ", "text":
                    '/bin/wast --verbose /root/test/aux/libc/exit-registry.wast; exit "$?"\n'}],
            }
            scenarios.append(("exit-legacy-native", "legacy-exit-browser.json", legacy_exit_scenario))
        if args.environment:
            environment_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 113,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-environment.wasm", "mode": 493, "source": str(build / "pthread-environment.wasm")},
                    {"path": "/usr/bin/java-environment-exec", "mode": 493, "source": str(build / "pthread-environment.wasm")},
                    {"path": "/tmp/java-environment.so.wasm", "mode": 420, "source": str(build / "pthread-environment-worker.wasm")},
                    {"path": "/tmp/java-environment.wast", "mode": 420, "source": str(INPUTS / "pthread-environment-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-environment.wasm > /tmp/java-environment.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-environment-status.txt; "
                    "/bin/wast --verbose /tmp/java-environment.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-environment-native", "pthread-environment-browser.json", environment_scenario))
            legacy_environment_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 35,
                "exitStatus": 0, "files": [],
                "events": [{"after": "# ", "text":
                    '/bin/wast --verbose /root/test/aux/libc/environment.wast; exit "$?"\n'}],
            }
            scenarios.append(("environment-legacy-native", "legacy-environment-browser.json", legacy_environment_scenario))
        if args.libc_state:
            libc_state_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 131,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-libc-state.wasm", "mode": 493, "source": str(build / "pthread-libc-state.wasm")},
                    {"path": "/tmp/java-libc-state.so.wasm", "mode": 420, "source": str(build / "pthread-libc-state-worker.wasm")},
                    {"path": "/tmp/java-libc-state.wast", "mode": 420, "source": str(INPUTS / "pthread-libc-state-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-libc-state.wasm > /tmp/java-libc-state.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-libc-state-status.txt; "
                    "/bin/wast --verbose /tmp/java-libc-state.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-libc-state-native", "pthread-libc-state-browser.json", libc_state_scenario))
            legacy_libc_state_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 32,
                "exitStatus": 0, "files": [],
                "events": [{"after": "# ", "text":
                    'status=0; /bin/wast --verbose /root/test/aux/libc/calendar-state.wast || status=$?; '
                    '/bin/wast --verbose /root/test/aux/libc/locale-wide.wast || status=$?; '
                    '/bin/wast --verbose /root/test/aux/libc/entropy-messages.wast || status=$?; exit "$status"\n'}],
            }
            scenarios.append(("libc-state-legacy-native", "legacy-libc-state-browser.json", legacy_libc_state_scenario))
        if args.conditions:
            condition_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 140,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-condition.wasm", "mode": 493, "source": str(build / "pthread-condition.wasm")},
                    {"path": "/tmp/java-condition.so.wasm", "mode": 420, "source": str(build / "pthread-condition-worker.wasm")},
                    {"path": "/tmp/java-condition.wast", "mode": 420, "source": str(INPUTS / "pthread-condition-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-condition.wasm > /tmp/java-condition.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-condition-status.txt; "
                    "/bin/wast --verbose /tmp/java-condition.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-condition-native", "pthread-condition-browser.json", condition_scenario))
        if args.semaphores:
            semaphore_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 162,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-semaphore.wasm", "mode": 493, "source": str(build / "pthread-semaphore.wasm")},
                    {"path": "/tmp/java-semaphore.so.wasm", "mode": 420, "source": str(build / "pthread-semaphore-worker.wasm")},
                    {"path": "/tmp/java-semaphore.wast", "mode": 420, "source": str(INPUTS / "pthread-semaphore-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-semaphore.wasm > /tmp/java-semaphore.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-semaphore-status.txt; "
                    "/bin/wast --verbose /tmp/java-semaphore.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-semaphore-native", "pthread-semaphore-browser.json", semaphore_scenario))
        if args.signals:
            signal_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 272, "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-signals.wasm", "mode": 493, "source": str(build / "pthread-signals.wasm")},
                    {"path": "/tmp/java-signals.so.wasm", "mode": 420, "source": str(build / "pthread-signals-worker.wasm")},
                    {"path": "/tmp/java-signals.wast", "mode": 420, "source": str(INPUTS / "pthread-signals-runtime.wast")},
                    {"path": "/tmp/java-signals-boundary.wast", "mode": 420, "source": str(INPUTS / "pthread-signals-boundary.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-signals.wasm > /tmp/java-signals.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-signals-status.txt; "
                    "status=0; /bin/wast --verbose /tmp/java-signals.wast || status=$?; "
                    "/bin/wast --verbose /tmp/java-signals-boundary.wast || status=$?; exit \"$status\"\n"}],
            }
            scenarios.append(("pthread-signals-native", "pthread-signals-browser.json", signal_scenario))
        if args.scalar_calls:
            scalar_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 117,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-scalar.wasm", "mode": 493, "source": str(build / "scalar-call.wasm")},
                    {"path": "/tmp/java-scalar.so.wasm", "mode": 420, "source": str(build / "scalar-call-worker.wasm")},
                    {"path": "/tmp/java-scalar.wast", "mode": 420, "source": str(INPUTS / "scalar-call-runtime.wast")},
                    {"path": "/tmp/java-scalar-boundary.wast", "mode": 420, "source": str(INPUTS / "scalar-call-boundary.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-scalar.wasm > /tmp/java-scalar.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-scalar-status.txt; "
                    "status=0; /bin/wast --verbose /tmp/java-scalar.wast || status=$?; "
                    "/bin/wast --verbose /tmp/java-scalar-boundary.wast || status=$?; exit \"$status\"\n"}],
            }
            scenarios.append(("scalar-call-native", "scalar-call-browser.json", scalar_scenario))
        if args.rwlocks:
            rwlock_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 272,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-rwlock.wasm", "mode": 493, "source": str(build / "pthread-rwlock.wasm")},
                    {"path": "/tmp/java-rwlock.so.wasm", "mode": 420, "source": str(build / "pthread-rwlock-worker.wasm")},
                    {"path": "/tmp/java-rwlock.wast", "mode": 420, "source": str(INPUTS / "pthread-rwlock-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-rwlock.wasm > /tmp/java-rwlock.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-rwlock-status.txt; "
                    "/bin/wast --verbose /tmp/java-rwlock.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-rwlock-native", "pthread-rwlock-browser.json", rwlock_scenario))
        if args.once:
            once_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 149,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-once.wasm", "mode": 493, "source": str(build / "pthread-once.wasm")},
                    {"path": "/tmp/java-once.so.wasm", "mode": 420, "source": str(build / "pthread-once-worker.wasm")},
                    {"path": "/tmp/java-once.wast", "mode": 420, "source": str(INPUTS / "pthread-once-runtime.wast")},
                    {"path": "/tmp/java-once-boundary.wast", "mode": 420, "source": str(INPUTS / "pthread-once-boundary.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-once.wasm > /tmp/java-once.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-once-status.txt; "
                    "status=0; /bin/wast --verbose /tmp/java-once.wast || status=$?; "
                    "/bin/wast --verbose /tmp/java-once-boundary.wast || status=$?; exit \"$status\"\n"}],
            }
            scenarios.append(("pthread-once-native", "pthread-once-browser.json", once_scenario))
        if args.cleanups:
            cleanup_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 264,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-cleanup.wasm", "mode": 493, "source": str(build / "pthread-cleanup.wasm")},
                    {"path": "/tmp/java-cleanup-initial.wasm", "mode": 493, "source": str(build / "pthread-cleanup-initial.wasm")},
                    {"path": "/tmp/java-cleanup.so.wasm", "mode": 420, "source": str(build / "pthread-cleanup-worker.wasm")},
                    {"path": "/usr/lib/waste/shared-v1/java-cleanup.so.wasm", "mode": 420, "source": str(build / "pthread-cleanup-worker.wasm")},
                    {"path": "/tmp/java-loader-cancel.so.wasm", "mode": 420, "source": str(build / "pthread-loader-cancel-dso.wasm")},
                    {"path": "/tmp/java-loader-dtor-cancel.so.wasm", "mode": 420, "source": str(build / "pthread-loader-dtor-cancel-dso.wasm")},
                    {"path": "/tmp/java-cleanup.wast", "mode": 420, "source": str(INPUTS / "pthread-cleanup-runtime.wast")},
                    {"path": "/tmp/java-cleanup-boundary.wast", "mode": 420, "source": str(INPUTS / "pthread-cleanup-boundary.wast")},
                ],
                "events": [{"after": "# ", "text": '/tmp/java-cleanup.wasm > /tmp/java-cleanup-0.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-0-status.txt; /tmp/java-cleanup-initial.wasm > /tmp/java-cleanup-1.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-1-status.txt; /tmp/java-cleanup.wasm exhaust > /tmp/java-cleanup-2.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-2-status.txt; /tmp/java-cleanup-initial.wasm process-exit > /tmp/java-cleanup-3.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-3-status.txt; /tmp/java-cleanup-initial.wasm immediate > /tmp/java-cleanup-4.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-4-status.txt; /tmp/java-cleanup-initial.wasm trap > /tmp/java-cleanup-5.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-5-status.txt; /tmp/java-cleanup-initial.wasm exec > /tmp/java-cleanup-6.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-6-status.txt; /tmp/java-cleanup-initial.wasm exec-fail > /tmp/java-cleanup-7.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-7-status.txt; /tmp/java-cleanup.wasm cancel > /tmp/java-cleanup-8.bin; printf \'%s\\n\' "$?" > /tmp/java-cleanup-8-status.txt; status=0; /bin/wast --verbose /tmp/java-cleanup.wast || status=$?; /bin/wast --verbose /tmp/java-cleanup-boundary.wast || status=$?; exit "$status"\n'}],
            }
            cleanup_scenario["events"][0]["text"] = cleanup_scenario["events"][0]["text"].replace(
                "status=0; /bin/wast --verbose /tmp/java-cleanup.wast",
                "/tmp/java-cleanup.wasm atfork > /tmp/java-cleanup-9.bin; "
                "printf '%s\\n' \"$?\" > /tmp/java-cleanup-9-status.txt; "
                "status=0; /bin/wast --verbose /tmp/java-cleanup.wast")
            cleanup_scenario["events"][0]["text"] = cleanup_scenario["events"][0]["text"].replace(
                "/tmp/java-cleanup.wasm atfork >",
                "/tmp/java-cleanup.wasm creat-cancel > /tmp/java-cleanup-creat.bin || exit $?; "
                "/tmp/java-cleanup.wasm atfork >")
            cleanup_scenario["events"][0]["text"] = cleanup_scenario["events"][0]["text"].replace(
                "/tmp/java-cleanup.wasm atfork >",
                "/tmp/java-cleanup.wasm loader-cancel > /tmp/java-cleanup-loader.bin || exit $?; "
                "/tmp/java-cleanup.wasm loader-dtor-cancel > /tmp/java-cleanup-loader-dtor.bin || exit $?; "
                "/tmp/java-cleanup.wasm atfork >")
            cleanup_scenario["events"][0]["text"] = cleanup_scenario["events"][0]["text"].replace(
                "/tmp/java-cleanup.wasm loader-cancel >",
                "/tmp/java-cleanup.wasm clockwait-cancel > /tmp/java-cleanup-clockwait.bin; "
                "printf '%s\\n' \"$?\" > /tmp/java-cleanup-clockwait-status.txt; "
                "/tmp/java-cleanup.wasm loader-cancel >")
            cleanup_scenario["events"][0]["text"] = cleanup_scenario["events"][0]["text"].replace(
                "/tmp/java-cleanup.wasm loader-cancel >",
                "/tmp/java-cleanup.wasm buffered-stdio-cancel || exit $?; "
                "/tmp/java-cleanup.wasm stdio-points > /tmp/java-cleanup-stream-points.bin || exit $?; "
                "/tmp/java-cleanup.wasm loader-cancel >")
            scenarios.append(("pthread-cleanup-native", "pthread-cleanup-browser.json", cleanup_scenario))
        if args.tls_dtors:
            tls_dtor_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 151,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-tls-dtor.wasm", "mode": 493, "source": str(build / "tls-dtor.wasm")},
                    {"path": "/tmp/java-tls-dtor-initial.wasm", "mode": 493, "source": str(build / "tls-dtor-initial.wasm")},
                    {"path": "/usr/lib/waste/shared-v1/java-tls-dtor.so.wasm", "mode": 420, "source": str(build / "tls-dtor-worker.wasm")},
                    {"path": "/tmp/java-tls-dtor.so.wasm", "mode": 420, "source": str(build / "tls-dtor-worker.wasm")},
                    {"path": "/tmp/java-tls-dtor.wast", "mode": 420, "source": str(INPUTS / "tls-dtor-runtime.wast")},
                    {"path": "/tmp/java-tls-dtor-boundary.wast", "mode": 420, "source": str(INPUTS / "tls-dtor-boundary.wast")},
                ],
                "events": [{"after": "# ", "text": '/tmp/java-tls-dtor.wasm > /tmp/java-tls-dtor-0.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-0-status.txt; /tmp/java-tls-dtor-initial.wasm initial > /tmp/java-tls-dtor-1.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-1-status.txt; /tmp/java-tls-dtor-initial.wasm return > /tmp/java-tls-dtor-2.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-2-status.txt; /tmp/java-tls-dtor-initial.wasm exit > /tmp/java-tls-dtor-3.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-3-status.txt; /tmp/java-tls-dtor-initial.wasm worker-exit > /tmp/java-tls-dtor-4.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-4-status.txt; /tmp/java-tls-dtor-initial.wasm immediate > /tmp/java-tls-dtor-5.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-5-status.txt; /tmp/java-tls-dtor-initial.wasm exec > /tmp/java-tls-dtor-6.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-6-status.txt; /tmp/java-tls-dtor-initial.wasm trap > /tmp/java-tls-dtor-7.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-7-status.txt; /tmp/java-tls-dtor.wasm teardown-trap > /tmp/java-tls-dtor-8.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-8-status.txt; /tmp/java-tls-dtor.wasm teardown-yield > /tmp/java-tls-dtor-9.bin; printf \'%s\\n\' "$?" > /tmp/java-tls-dtor-9-status.txt; status=0; /bin/wast --verbose /tmp/java-tls-dtor.wast || status=$?; /bin/wast --verbose /tmp/java-tls-dtor-boundary.wast || status=$?; exit "$status"\n'}],
            }
            scenarios.append(("tls-dtor-native", "tls-dtor-browser.json", tls_dtor_scenario))
        if args.constructor_keys:
            constructor_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 79,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-ctor.wasm", "mode": 493, "source": str(build / "constructor-key.wasm")},
                    {"path": "/tmp/java-ctor.so.wasm", "mode": 420, "source": str(build / "constructor-key-worker.wasm")},
                    {"path": "/tmp/java-ctor-leaf.so.wasm", "mode": 420, "source": str(build / "constructor-leaf.wasm")},
                    {"path": "/tmp/java-ctor.wast", "mode": 420, "source": str(INPUTS / "constructor-key-runtime.wast")},
                ],
                "events": [{"after": "# ", "text": '/tmp/java-ctor.wasm > /tmp/java-ctor-0.bin; printf \'%s\\n\' "$?" > /tmp/java-ctor-0-status.txt; /tmp/java-ctor.wasm trap > /tmp/java-ctor-1.bin; printf \'%s\\n\' "$?" > /tmp/java-ctor-1-status.txt; /tmp/java-ctor.wasm yield > /tmp/java-ctor-2.bin; printf \'%s\\n\' "$?" > /tmp/java-ctor-2-status.txt; /tmp/java-ctor.wasm exit > /tmp/java-ctor-3.bin; printf \'%s\\n\' "$?" > /tmp/java-ctor-3-status.txt; /tmp/java-ctor.wasm nested-trap > /tmp/java-ctor-4.bin; printf \'%s\\n\' "$?" > /tmp/java-ctor-4-status.txt; /bin/wast --verbose /tmp/java-ctor.wast; exit "$?"\n'}],
            }
            scenarios.append(("constructor-key-native", "constructor-key-browser.json", constructor_scenario))
        if args.keys:
            key_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 135,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-keys.wasm", "mode": 493, "source": str(build / "pthread-key.wasm")},
                    {"path": "/tmp/java-keys.so.wasm", "mode": 420, "source": str(build / "pthread-key-worker.wasm")},
                    {"path": "/tmp/java-key-import.so.wasm", "mode": 420, "source": str(build / "pthread-key-import.wasm")},
                    {"path": "/tmp/java-keys.wast", "mode": 420, "source": str(INPUTS / "pthread-key-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-keys.wasm > /tmp/java-keys.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-keys-status.txt; "
                    "/bin/wast --verbose /tmp/java-keys.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-key-native", "pthread-key-browser.json", key_scenario))
        if args.thread_finalization:
            finalization_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 61,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-thread-finalize.wasm", "mode": 493, "source": str(build / "thread-finalize.wasm")},
                    {"path": "/tmp/java-finalize.so.wasm", "mode": 420, "source": str(build / "thread-finalize-worker.wasm")},
                    {"path": "/tmp/java-thread-finalize.wast", "mode": 420, "source": str(INPUTS / "thread-finalize-runtime.wast")},
                    {"path": "/tmp/java-thread-finalize-boundary.wast", "mode": 420, "source": str(INPUTS / "thread-finalize-boundary.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-thread-finalize.wasm > /tmp/java-thread-finalize.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-thread-finalize-status.txt; "
                    "status=0; /bin/wast --verbose /tmp/java-thread-finalize.wast || status=$?; "
                    "/bin/wast --verbose /tmp/java-thread-finalize-boundary.wast || status=$?; exit \"$status\"\n"}],
            }
            scenarios.append(("thread-finalize-native", "thread-finalize-browser.json", finalization_scenario))
        if args.callback_pins:
            callback_pin_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 87,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-callback-pin.wasm", "mode": 493, "source": str(build / "callback-pin.wasm")},
                    {"path": "/usr/bin/java-callback-exec", "mode": 493, "source": str(build / "callback-pin.wasm")},
                    {"path": "/tmp/java-callback.so.wasm", "mode": 420, "source": str(build / "callback-pin-worker.wasm")},
                    {"path": "/tmp/java-callback-pin.wast", "mode": 420, "source": str(INPUTS / "callback-pin-runtime.wast")},
                    {"path": "/tmp/java-callback-pin-boundary.wast", "mode": 420, "source": str(INPUTS / "callback-pin-boundary.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-callback-pin.wasm > /tmp/java-callback-pin.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-callback-pin-status.txt; "
                    "status=0; /bin/wast --verbose /tmp/java-callback-pin.wast || status=$?; "
                    "/bin/wast --verbose /tmp/java-callback-pin-boundary.wast || status=$?; exit \"$status\"\n"}],
            }
            scenarios.append(("callback-pin-native", "callback-pin-browser.json", callback_pin_scenario))
        if args.resource_limits:
            rlimit_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 163,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-rlimit.wasm", "mode": 493, "source": str(build / "pthread-rlimit.wasm")},
                    {"path": "/usr/bin/java-rlimit-exec", "mode": 493, "source": str(build / "pthread-rlimit.wasm")},
                    {"path": "/tmp/java-rlimit.so.wasm", "mode": 420, "source": str(build / "pthread-rlimit-worker.wasm")},
                    {"path": "/tmp/java-rlimit.wast", "mode": 420, "source": str(INPUTS / "pthread-rlimit-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-rlimit.wasm > /tmp/java-rlimit.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-rlimit-status.txt; "
                    "/bin/wast --verbose /tmp/java-rlimit.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-rlimit-native", "pthread-rlimit-browser.json", rlimit_scenario))
            legacy_rlimit_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 67,
                "exitStatus": 0, "files": [],
                "events": [{"after": "# ", "text":
                    'status=0; /bin/wast --verbose /root/test/system/libc/resource-limits.wast || status=$?; '
                    '/bin/wast --verbose /root/test/system/libc/time-resource.wast || status=$?; exit "$status"\n'}],
            }
            scenarios.append(("rlimit-legacy-native", "legacy-rlimit-browser.json", legacy_rlimit_scenario))
        if args.accounts:
            account_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 108,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-accounts.wasm", "mode": 493, "source": str(build / "pthread-accounts.wasm")},
                    {"path": "/tmp/java-accounts.so.wasm", "mode": 420, "source": str(build / "pthread-accounts-worker.wasm")},
                    {"path": "/tmp/java-accounts.wast", "mode": 420, "source": str(INPUTS / "pthread-accounts-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-accounts.wasm > /tmp/java-accounts.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-accounts-status.txt; "
                    "/bin/wast --verbose /tmp/java-accounts.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-accounts-native", "pthread-accounts-browser.json", account_scenario))
            legacy_account_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 88,
                "exitStatus": 0, "files": [],
                "events": [{"after": "# ", "text":
                    'status=0; /bin/wast --verbose /root/test/aux/libc/accounts.wast || status=$?; '
                    '/bin/wast --verbose /root/test/aux/libc/reentrant-accounts.wast || status=$?; exit "$status"\n'}],
            }
            scenarios.append(("accounts-legacy-native", "legacy-accounts-browser.json", legacy_account_scenario))
        if args.credentials:
            credential_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 115,
                "exitStatus": 0,
                "files": [
                    {"path": "/tmp/java-credentials.wasm", "mode": 493, "source": str(build / "pthread-credentials.wasm")},
                    {"path": "/usr/bin/java-credentials-exec", "mode": 493, "source": str(build / "pthread-credentials.wasm")},
                    {"path": "/tmp/java-credentials.so.wasm", "mode": 420, "source": str(build / "pthread-credentials-worker.wasm")},
                    {"path": "/tmp/java-credentials.wast", "mode": 420, "source": str(INPUTS / "pthread-credentials-runtime.wast")},
                ],
                "events": [{"after": "# ", "text":
                    "/tmp/java-credentials.wasm > /tmp/java-credentials.bin; "
                    "printf '%s\\n' \"$?\" > /tmp/java-credentials-status.txt; "
                    "/bin/wast --verbose /tmp/java-credentials.wast; exit \"$?\"\n"}],
            }
            scenarios.append(("pthread-credentials-native", "pthread-credentials-browser.json", credential_scenario))
            legacy_credential_scenario = {
                "fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 116,
                "exitStatus": 0, "files": [],
                "events": [{"after": "# ", "text":
                    'status=0; /bin/wast --verbose /root/test/aux/libc/credentials.wast || status=$?; '
                    '/bin/wast --verbose /root/test/aux/libc/accounts.wast || status=$?; '
                    '/bin/wast --verbose /root/test/aux/libc/reentrant-accounts.wast || status=$?; exit "$status"\n'}],
            }
            scenarios.append(("credentials-legacy-native", "legacy-credentials-browser.json", legacy_credential_scenario))
        if args.memory_profiles:
            for profile in ["legacy", "shared"]:
                selected = json.loads(json.dumps(scenario))
                selected["assertions"] = 31
                selected["files"][0]["source"] = str(build / ("profile-" + profile + ".wasm"))
                if profile == "shared":
                    selected["files"][2]["source"] = str(INPUTS / "compiler-abi-shared.wast")
                selected["files"][1]["source"] = str(build / (
                    "shared-callback.wasm" if profile == "shared" else "callback.wasm"))
                selected["files"].extend([
                    {"path": "/tmp/java-foreign.so.wasm", "mode": 420, "source": str(build / (
                        "callback.wasm" if profile == "shared" else "shared-callback.wasm"))},
                    {"path": "/tmp/java-profile.wast", "mode": 420,
                     "source": str(INPUTS / "memory-profile-rejection.wast")},
                ])
                selected["events"][0]["text"] = selected["events"][0]["text"].replace(
                    '/bin/wast --verbose /tmp/java-compiler-abi.wast; exit "$?"',
                    'status=0; /bin/wast --verbose /tmp/java-compiler-abi.wast || status=$?; '
                    '/bin/wast --verbose /tmp/java-profile.wast || status=$?; exit "$status"')
                scenarios.append(("profile-" + profile, "profile-" + profile + "-browser.json", selected))
        for _, filename, selected in scenarios:
            (build / filename).write_text(json.dumps(selected, indent=2) + "\n")
        if args.run:
            for label, _, selected in scenarios:
                run_dir = Path(tempfile.mkdtemp(prefix=label + "-run-", dir=build))
                script = selected["events"][0]["text"]
                (run_dir / "commands.sh").write_text(script)
                report[label + "_results"] = str(run_dir / "results.json")
                argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000",
                        "--result-file", run_dir / "results.json"]
                for file in selected["files"]:
                    argv.extend(["--stage-file", file["path"], format(file["mode"], "o"), file["source"]])
                argv.extend([SDK / "usr/bin/bash", "--norc"])
                command(label + "-run", argv, input=script)
                report[label] = "passed; canonical WAST results at " + label + "_results"
            if args.once:
                recursive_dir = Path(tempfile.mkdtemp(prefix="once-recursive-run-", dir=build))
                recursive_report = recursive_dir / "results.json"
                report["once_recursive_results"] = str(recursive_report)
                recursive = command("pthread-once-recursive-run", [args.runner, "--vfs-root", SDK,
                    "--timeout-ms", "5000", "--result-file", recursive_report,
                    build / "pthread-once.wasm", "recursive"], required=False)
                outcome = json.loads(recursive_report.read_text())
                if recursive.returncode != 124 or not recursive.stdout.startswith("ONCE") or recursive.stdout.count("ONCE") != 1 or not outcome["timedOut"] or outcome["exited"]:
                    raise RuntimeError("recursive entry must park until host timeout without reentering its initializer")
            if args.signals:
                parked_dir = Path(tempfile.mkdtemp(prefix="sigwait-parked-run-", dir=build))
                parked_report = parked_dir / "results.json"
                parked = command("sigwait-parked-run", [args.runner, "--vfs-root", SDK,
                    "--timeout-ms", "5000", "--result-file", parked_report,
                    build / "pthread-signals.wasm", "park"], required=False)
                outcome = json.loads(parked_report.read_text())
                report["sigwait_parked_results"] = str(parked_report)
                if parked.returncode != 124 or not parked.stdout.startswith("SIGW") or parked.stdout.count("SIGW") != 1 or not outcome["timedOut"] or outcome["exited"]:
                    raise RuntimeError("a signal waiter must park until notification or host interruption")
            if args.scalar_calls:
                report["scalar_terminal_results"] = {}
                for mode in ("park", "trap", "oversized"):
                    terminal_dir = Path(tempfile.mkdtemp(prefix="scalar-" + mode + "-run-", dir=build))
                    terminal_report = terminal_dir / "results.json"
                    terminal = command("scalar-" + mode + "-run", [args.runner, "--vfs-root", SDK,
                        "--timeout-ms", "5000", "--result-file", terminal_report,
                        build / ("scalar-oversized.wasm" if mode == "oversized" else "scalar-call.wasm"), mode], required=False)
                    outcome = json.loads(terminal_report.read_text())
                    report["scalar_terminal_results"][mode] = str(terminal_report)
                    if mode == "park":
                        valid = terminal.returncode == 124 and terminal.stdout.startswith("SCAL") and terminal.stdout.count("SCAL") == 1 and outcome["timedOut"] and not outcome["exited"]
                    elif mode == "trap":
                        valid = terminal.returncode == 127 and terminal.stdout == "SCAL" and not outcome["timedOut"] and outcome["exited"] and outcome["exitStatus"] == 127
                    else:
                        valid = terminal.returncode == 126 and "unsupported validation" in terminal.stdout and not outcome["timedOut"] and "unsupported validation" in outcome["error"]
                    if not valid:
                        raise RuntimeError("scalar terminal outcome mismatch for " + mode + ": " + json.dumps(outcome))
            report["codegen"]["atomic"]["runtime_support"] = "native atomic-runtime.wast passed (24 assertions)"
    except (ValueError, OSError, RuntimeError) as error:
        report["error"] = str(error)
        parser.exit(1, str(error) + "\n")
    finally:
        (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Compiler/ABI report: {build / 'report.json'}")
    if args.run:
        print(f"Canonical WAST: typed DSO, atomic and word-wait execution passed; logs in {build}")
        if args.memory_profiles:
            print("Canonical WAST: legacy/shared provider graphs and opposite-profile DSO rejection passed")
        if args.tls_templates:
            print("Canonical WAST: explicit C/C++ TLS template initialization passed (no pthread claim)")
        if args.pthreads:
            print("Canonical WAST: public pthread lifecycle, DSO callbacks and thread-local errno passed (libc locking remains open)")
        if args.mutexes:
            print("Canonical WAST: contended C/C++ mutex ownership, recursion and timed locking passed (other libc locking remains open)")
        if args.conditions:
            print("Canonical WAST: C/C++ condition notification, absolute deadlines, mutex binding/reacquisition and monitor handoff passed")
        if args.semaphores:
            print("Canonical WAST: C/C++ semaphore handoff, deadlines, errno, busy destruction and signal-handler posting passed")
        if args.callback_pins:
            print("Canonical WAST: retained C/C++ callback lifetime, blocked unload, private fork/exec identities and strict scalar ABI passed")
        if args.thread_finalization:
            print("Canonical WAST: resumable C/C++ thread finalization, join/detach ordering, retained DSO and private fork binding passed")
        if args.signals:
            print("Canonical WAST: process/thread pending queues, mask inheritance, synchronous acceptance, handler identity and fork passed")
        if args.scalar_calls:
            print("Canonical WAST: scalar libffi calls, mixed-width storage, nested callbacks, signal delivery, fork/exit and mapping identity passed")
        if args.rwlocks:
            print("Canonical WAST: read/write ownership, FIFO/batched progress, timed waits, cancellation cleanup, fork repair and bounded reader admission passed")
        if args.once:
            print("Canonical WAST: C/C++ once publication, initializer exit/retry, fork barriers, paired code leases and recursive parking passed")
        if args.cleanups:
            print("Canonical WAST: cleanup macros, preserved stack arguments, code lifetime and process transitions passed")
        if args.tls_dtors:
            print("Canonical WAST: compiler C++ TLS destructors, code/home DSO lifetime, fork repair and exit ordering passed")
        if args.constructor_keys:
            print("Canonical WAST: constructor callback publication, nested/self loads and fatal hook outcomes passed")
        if args.keys:
            print("Canonical WAST: pthread keys, TLS isolation, destructor iterations, concurrent deletion and fork ownership passed")

        if args.allocator:
            print("Canonical WAST: concurrent C/C++ heap allocation, resizing, alignment, zeroing and errno passed (other libc synchronization remains open)")

        if args.stdio:
            print("Canonical WAST: recursive stream locking, record/line serialization, blocked I/O, global flush/close and buffering passed")

        if args.exit_registrations:
            print("Canonical WAST: concurrent exit registration/claims, reentrant callbacks, process atexit code leases/fork repair and sealed cleanup passed; scoped C++ ownership/termination uses test-java-dso-profile")
        if args.environment:
            print("Canonical WAST: synchronized environment mutation, stable values, exhaustion rollback and fork/exec inheritance passed")
        if args.libc_state:
            print("Canonical WAST: TLS scratch, fixed locale/domain state, bounded UTC conversion, serialized rand and exclusive temporary files passed")
        if args.credentials:
            print("Canonical WAST: kernel-owned credentials/groups, cross-thread updates, privilege checks and fork/exec inheritance passed")
        if args.accounts:
            print("Canonical WAST: owned account snapshots, concurrent lookups, TLS result structs, enumeration claims and exhaustion rollback passed")
        if args.resource_limits:
            print("Canonical WAST: kernel-owned descriptor/stack limits, concurrent tuples, actual admission/privilege checks and fork/exec inheritance passed")


if __name__ == "__main__":
    main()
