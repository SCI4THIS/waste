#!/usr/bin/env python3
"""Stage and configure the pinned OpenJDK Zero source for WASTE."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
PACKAGE = Path(__file__).resolve().parent
sys.path.insert(0, str(PACKAGE.parent))
from prepare import REPO, boot_tools, output_path, sources, stage_one
sys.path.insert(0, str(REPO / "src/html-rt/tools"))
from wasm_signatures import Reader, inspect
from lookup_reference import reference as lookup_reference


def command(argv, **kwargs):
    subprocess.run([str(arg) for arg in argv], check=True, **kwargs)


def executable(name):
    path = shutil.which(name)
    if not path:
        raise ValueError(f"required host tool is missing: {name}")
    return str(Path(path).absolute())


def write_changed(path, text):
    if not path.is_file() or path.read_text() != text:
        path.write_text(text)


def fingerprint(paths):
    digest = hashlib.sha256()
    for path in sorted(set(paths)):
        digest.update(str(path).encode() + b"\0")
        digest.update(path.read_bytes())
    return digest.hexdigest()


def sdk_inputs():
    return [path for directory in [REPO / "src/vfs/usr/include",
            REPO / "src/vfs/usr/lib/waste/cc/include", REPO / "build/aux/clang/cxx/include/c++/v1"]
            for path in directory.rglob("*") if path.is_file()]


def waste_java_exports(config):
    """Export static JDK entry points except unavailable process handles."""
    libraries = config / "support/modules_libs"
    archives = sorted(path for module in ("java.base", "java.desktop")
                      for path in (libraries / module).rglob("*.a"))
    required = {libraries / "java.base/libjava.a",
                libraries / "java.base/zero/libjvm.a",
                libraries / "java.desktop/libawt.a",
                libraries / "java.desktop/libawt_headless.a"}
    if not required.issubset(archives):
        raise ValueError(f"java.base native archives are missing under {libraries}")
    nm = executable("llvm-nm")
    exports = set()
    unsupported_objects = set()
    for archive in archives:
        result = subprocess.run([nm, "--print-file-name", "--defined-only", str(archive)], check=True,
                                text=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        for line in result.stdout.splitlines():
            fields = line.split()
            if len(fields) < 3 or fields[-2].upper() not in {"T", "W"}:
                continue
            object_name = fields[0].rstrip(":").rsplit(":", 1)[-1]
            symbol = fields[-1]
            if object_name not in unsupported_objects and symbol.startswith(
                    ("Java_", "JDK_", "JNU_", "JVM_", "ZIP_")):
                exports.add(symbol)
    if not exports:
        raise ValueError(f"no exportable JNI symbols found in {archives[0]}")
    required = {"Java_java_lang_System_registerNatives",
                "Java_java_lang_Class_registerNatives",
                "Java_java_lang_Thread_registerNatives"}
    if not required.issubset(exports):
        raise ValueError("libjava.a is missing essential bootstrap JNI symbols")
    return " ".join(item for symbol in sorted(exports)
                    for item in ("-Xlinker", "--export=" + symbol))


def compile_crt(compiler, flags, source, output):
    dependency = output.with_suffix(".d")
    argv = [compiler, *flags, "-MD", "-MF", str(dependency), "-c", str(source), "-o", str(output)]
    stamp = output.with_suffix(".inputs")
    compiler_stat = Path(executable(compiler)).stat()

    def signature():
        if not dependency.is_file():
            return None
        inputs = shlex.split(dependency.read_text().replace("\\\n", "").split(":", 1)[1])
        if not inputs or any(not Path(path).is_file() for path in inputs):
            return None
        return hashlib.sha256(json.dumps(argv).encode() +
            fingerprint([Path(path) for path in inputs]).encode() +
            str((compiler_stat.st_size, compiler_stat.st_mtime_ns)).encode()).hexdigest()

    digest = signature()
    if digest and output.is_file() and stamp.is_file() and stamp.read_text() == digest:
        return
    command(argv)
    digest = signature()
    if not digest:
        raise ValueError("the CRT compiler did not produce usable header dependencies")
    stamp.write_text(digest)


def stage(build, pinned):
    source = build / "source"
    stage_one(pinned["jdk21u"], source)
    patches = sorted((PACKAGE / "patches").glob("*.patch"))
    overlays = sorted(p for p in (PACKAGE / "overlay").rglob("*") if p.is_file())
    digest = hashlib.sha256(b"".join(str(p.relative_to(PACKAGE)).encode() + b"\0" +
                             p.read_bytes() for p in patches + overlays)).hexdigest()
    stamp = source / ".waste-target-patches"
    manifest = source / ".waste-target-managed.json"
    if stamp.is_file() and stamp.read_text().strip() == digest and manifest.is_file():
        return source
    previous = json.loads(manifest.read_text()) if manifest.is_file() else {}
    current = [str(p.relative_to(PACKAGE / "overlay")) for p in overlays]
    tracked = sorted({line[6:] for patch in patches for line in patch.read_text().splitlines()
                      if line.startswith(("--- a/", "+++ b/"))})
    managed = (set(previous.get("tracked", [])) | set(tracked) |
               set(previous.get("overlays", [])) | set(current))
    # Compose every patch (including overlapping files) before publishing any
    # result. Preserve unchanged bytes/mtimes so an OS overlay edit does not
    # force unrelated HotSpot units to rebuild through common patched headers.
    with tempfile.TemporaryDirectory(prefix=".waste-patch-", dir=build) as temporary:
        staging = Path(temporary)
        for name in managed:
            relative = Path(name)
            if relative.is_absolute() or ".." in relative.parts:
                raise ValueError(f"invalid managed source path: {relative}")
            upstream = REPO / pinned["jdk21u"]["path"] / relative
            if upstream.is_file():
                (staging / relative).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(upstream, staging / relative)
        for patch in patches:
            command(["patch", "--batch", "--fuzz=0", "-p1", "-i", patch], cwd=staging)
        for overlay in overlays:
            destination = staging / overlay.relative_to(PACKAGE / "overlay")
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(overlay, destination)
        for name in managed:
            candidate, destination = staging / name, source / name
            if candidate.is_file():
                if not destination.is_file() or destination.read_bytes() != candidate.read_bytes():
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(candidate, destination)
            else:
                destination.unlink(missing_ok=True)
    stamp.write_text(digest + "\n")
    manifest.write_text(json.dumps({"tracked": tracked, "overlays": current}, indent=2) + "\n")
    return source


def toolchain(build, args):
    sdk = REPO / "src/vfs"
    provider = sdk / "lib/waste/shared-v1/libc.so.wasm"
    if not provider.is_file():
        raise ValueError("install the shared-v1 libc provider before configuring Zero")
    if not (REPO / "build/aux/clang/cxx/include/c++/v1/__config").is_file():
        raise ValueError("build the guest C++ headers with make -C src/aux clang-cxx first")
    path_limit = re.search(r"^#define VFS_PATH_MAX_BYTES (\d+)$",
                          (REPO / "src/config.h").read_text(), re.M)
    if not path_limit:
        raise ValueError("the Zero target needs the configured engine pathname bound")
    flags = ["--target=wasm32", "-matomics", "-mbulk-memory", "-ftls-model=local-exec",
             "-DWASTE_WASM", "-DWASTE_SHARED_MEMORY_V1", "-D_FILE_OFFSET_BITS=64",
             "-DWASTE_PATH_MAX_BYTES=" + path_limit[1],
             "-ffreestanding", "-fno-builtin",
             "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib",
             "-isystem", str(sdk / "usr/include"), "-isystem",
             str(sdk / "usr/lib/waste/cc/include")]
    directory = build / "toolchain"
    directory.mkdir(parents=True, exist_ok=True)
    crt = directory / "crt.o"
    compile_crt(args.cc, [*flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS"],
                REPO / "src/aux/libc/waste-crt.c", crt)
    cxx_crt = directory / "cxx-main.o"
    compile_crt(args.cc, flags, PACKAGE / "cxx-main.c", cxx_crt)
    dso_crt = directory / "dso-crt.o"
    compile_crt(args.cc, flags, REPO / "src/aux/libc/waste-dso-crt.c", dso_crt)
    provider_info = inspect(provider)
    runtime = {key: value for key, value in provider_info["imports"].items()
               if key.startswith(("env:", "waste_kernel:"))}
    # libc's own imports are only a subset of the reviewed engine guest API.
    # Keep exact runtime types even for calls libc does not currently consume.
    review = json.loads((REPO / "src/html-rt/tools/sdk-api-policy.json").read_text())
    for name, signature in review["browser_adapter_review"]["signatures"].items():
        identity = "env:" + name
        if identity in runtime and runtime[identity] != signature:
            raise ValueError(f"provider/runtime signature disagreement: {identity}")
        runtime[identity] = signature
    runtime["waste_kernel:startup_v1"] = {"params": [], "results": [127]}
    runtime["waste_kernel:call_depth_remaining_v1"] = {"params": [], "results": [127]}
    runtime["waste_kernel:call_scalar_v1"] = {"params": [127, 127], "results": [127]}
    allowed = directory / "undefined-functions.txt"
    write_changed(allowed, "\n".join(sorted(set(provider_info["exports"]) |
                       {key.split(":", 1)[1] for key in runtime})) + "\n")
    # Preserve wasm-ld's basename: LLVM's multi-call lld selects its mode from it.
    ld = Path(shutil.which(args.ld) or args.ld).absolute()
    config = {"cc": shutil.which(args.cc), "cxx": shutil.which(args.cxx),
              "ld": str(ld), "flags": flags, "crt": str(crt), "cxx_crt": str(cxx_crt),
              "dso_crt": str(dso_crt),
              "provider": str(provider), "runtime_imports": runtime,
              "cxx_flags": ["-nostdinc++", "-isystem", str(REPO / "build/aux/clang/cxx/include/c++/v1")],
              "link_flags": ["-Wl,--no-entry,--import-memory,--import-table,--shared-memory",
                             "-Wl,--max-memory=2147483648",
                             "-Wl,--experimental-pic,--unresolved-symbols=report-all",
                             "-Wl,--allow-undefined-file=" + str(allowed),
                             "-Wl,--export=_start,--export=main,--export=__heap_base,--export=__data_end",
                             "-Wl,--export=__stack_pointer,--global-base=327680,--table-base=1024",
                             "-Wl,--export-if-defined=__tls_base,--export-if-defined=__tls_size",
                             "-Wl,--export-if-defined=__tls_align,--export-if-defined=__wasm_init_tls",
                             "-Wl,--export-if-defined=__waste_thread_start_v1"],
              "dso_link_flags": ["-Wl,--shared,--no-entry,--import-memory,--import-table,--shared-memory",
                                 "-Wl,--max-memory=2147483648",
                                 "-Wl,--unresolved-symbols=report-all",
                                 "-Wl,--allow-undefined-file=" + str(allowed),
                                 "-Wl,--export=__wasm_call_ctors,--export=__wasm_call_dtors",
                                 "-Wl,--export-if-defined=__wasm_apply_data_relocs",
                                 "-Wl,--export-if-defined=__tls_base,--export-if-defined=__tls_size",
                                 "-Wl,--export-if-defined=__tls_align,--export-if-defined=__wasm_init_tls"]}
    if not config["cc"] or not config["cxx"] or not ld.is_file():
        raise ValueError("Clang, Clang++ and wasm-ld are required")
    # OpenJDK hashes its CC/CXX command, but does not see implicit wrapper flags.
    # Use immutable profile paths so an ABI/driver/provider change invalidates
    # compiled objects through that existing dependency mechanism.
    profile_inputs = [PACKAGE / "compiler.py", REPO / "src/aux/libc/tools/shared_libc.py",
                      REPO / "src/html-rt/tools/wasm_signatures.py",
                      crt, cxx_crt, dso_crt, allowed, provider, *sdk_inputs()]
    tool_stats = [(str(Path(path).absolute()), Path(path).stat().st_size, Path(path).stat().st_mtime_ns)
                  for path in [config["cc"], config["cxx"], ld]]
    digest = hashlib.sha256((json.dumps(config, sort_keys=True) + fingerprint(profile_inputs) +
                            json.dumps(tool_stats)).encode()).hexdigest()
    profile = directory / "profiles" / digest
    profile.mkdir(parents=True, exist_ok=True)
    for original in [crt, cxx_crt, dso_crt, allowed]:
        target = profile / original.name
        if not target.is_file():
            shutil.copyfile(original, target)
    config["crt"], config["cxx_crt"] = str(profile / crt.name), str(profile / cxx_crt.name)
    config["dso_crt"] = str(profile / dso_crt.name)
    for key in ["link_flags", "dso_link_flags"]:
        config[key] = [flag.replace(str(allowed), str(profile / allowed.name))
                       for flag in config[key]]
    config_path = profile / "compiler.json"
    data = json.dumps(config, indent=2) + "\n"
    write_changed(config_path, data)
    # Keep the public probe helper's selected-profile description at its stable
    # path; actual configured compilers consume the immutable profile copy.
    write_changed(directory / "compiler.json", data)
    for name in ["cc", "cxx"]:
        wrapper = profile / ("waste-" + name)
        write_changed(wrapper, "#!/bin/sh\nexec " + shlex.join(
            [sys.executable, str(PACKAGE / "compiler.py"), str(config_path), name]) + ' "$@"\n')
        wrapper.chmod(0o755)
    return profile


def bootstrap(build, config, args):
    output = build / "probes"
    output.mkdir(parents=True, exist_ok=True)
    (output / "report.json").unlink(missing_ok=True)
    inputs = REPO / "src/engine/test/java-runtime"
    command(["make", "-f", PACKAGE / "probe.mk", "SPEC=" + str(config / "spec.gmk"),
             "JVM_VARIANT=zero", "WASTE_PROBE_SOURCE=" + str(inputs / "zero-bootstrap.cpp"),
             "WASTE_PROBE_OUTPUT=" + str(output / "bootstrap.wasm"),
             "WASTE_PROBE_ZERO_OUTPUT=" + str(output / "bootstrap-zero.wasm"), "bootstrap"], cwd=REPO)
    for name, diagnostic in [("missing-capability", "undefined symbol"),
                             ("wrong-libc", "incompatible libc signature"),
                             ("wrong-runtime", "unsupported target function import env:sigpending")]:
        result = subprocess.run([str(build / "toolchain/waste-cc"),
                    str(inputs / ("zero-" + name + ".c")), "-o", str(output / (name + ".wasm"))],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
        (output / (name + ".log")).write_text(result.stdout)
        if not result.returncode or diagnostic not in result.stdout:
            raise ValueError(f"the target driver did not reject {name}: {result.stdout}")
    wast = REPO / "src/vfs/root/test/system/java-runtime/zero-bootstrap.wast"
    files = [{"path": "/tmp/java-zero-bootstrap.wasm", "mode": 0o755,
              "source": str(output / "bootstrap.wasm")},
             {"path": "/tmp/java-zero-bootstrap-zero.wasm", "mode": 0o755,
              "source": str(output / "bootstrap-zero.wasm")},
             {"path": "/tmp/java-zero-bootstrap.wast", "mode": 0o644, "source": str(wast)}]
    shell = "status=0; "
    for name in ["java-zero-bootstrap", "java-zero-bootstrap-zero"]:
        shell += (f"/tmp/{name}.wasm > /tmp/java-zero-bootstrap.bin; "
                  "printf '%s\\n' \"$?\" > /tmp/java-zero-bootstrap-status.txt; "
                  "/bin/wast --verbose /tmp/java-zero-bootstrap.wast || status=$?; ")
    shell += 'exit "$status"\n'
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 93,
                "exitStatus": 0, "files": files,
                "events": [{"after": "# ", "text": shell, "drainTimers": True}]}
    (output / "zero-bootstrap-browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    argv = [str(args.runner.absolute()), "--vfs-root", str(REPO / "src/vfs"), "--timeout-ms", "60000"]
    for file in files:
        argv += ["--stage-file", file["path"], format(file["mode"], "o"), file["source"]]
    argv += [str(REPO / "src/vfs/usr/bin/bash"), "--norc"]
    command(argv, input=shell, text=True, cwd=REPO)
    (output / "report.json").write_text(json.dumps({"format": 1,
        "scope": "Configured Zero target/HotSpot Atomic/bootstrap; no JVM boot claim",
        "target": "wasm32-unknown-waste", "hotspot_cpu": "zero",
        "source_revision": (build / "source/.waste-source-revision").read_text().strip(),
        "patch_fingerprint": (build / "source/.waste-target-patches").read_text().strip(),
        "configure_fingerprint": (config / "waste-configure.inputs").read_text(),
        "native_assertions": 92, "browser_scenario_assertions": 93,
        "rejected": ["missing-capability", "wrong-libc", "wrong-runtime"],
        "artifacts": {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                      for p in [output / "bootstrap.wasm", output / "bootstrap-zero.wasm"]}}, indent=2) + "\n")


def signal_probes(build, config, args):
    output = build / "signal-probes"
    output.mkdir(parents=True, exist_ok=True)
    (output / "report.json").unlink(missing_ok=True)
    inputs = REPO / "src/engine/test/java-runtime"
    platform = build / "source/src/hotspot/os/waste"
    command(["make", "-f", PACKAGE / "probe.mk", "SPEC=" + str(config / "spec.gmk"),
             "JVM_VARIANT=zero", "WASTE_SIGNAL_VM_SOURCE=" + str(platform / "signals_waste.cpp"),
             "WASTE_SIGNAL_VM_OBJECT=" + str(output / "signals-vm.o"),
             "WASTE_SIGNAL_CORE_SOURCE=" + str(platform / "wasteSignalQueue.cpp"),
             "WASTE_SIGNAL_PROBE_SOURCE=" + str(inputs / "zero-signals.cpp"),
             "WASTE_SIGNAL_PROBE_OUTPUT=" + str(output / "signals.wasm"),
             "signal-object", "signal-core"], cwd=REPO)
    runner = args.runner.absolute()
    parked_report = output / "parked.json"
    parked_report.unlink(missing_ok=True)
    parked = subprocess.run([str(runner), "--vfs-root", str(REPO / "src/vfs"),
                "--timeout-ms", "5000", "--result-file", str(parked_report),
                str(output / "signals.wasm"), "park"],
                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
    (output / "parked.log").write_text(parked.stdout)
    outcome = json.loads(parked_report.read_text())
    if (parked.returncode != 124 or not parked.stdout.startswith("ZSIG") or
            parked.stdout.count("ZSIG") != 1 or not outcome["timedOut"] or outcome["exited"]):
        raise ValueError(f"the Zero signal queue did not park: {parked.stdout}")
    wast = REPO / "src/vfs/root/test/system/java-runtime/zero-signals.wast"
    files = [{"path": "/tmp/java-zero-signals.wasm", "mode": 0o755,
              "source": str(output / "signals.wasm")},
             {"path": "/tmp/java-zero-signals.wast", "mode": 0o644, "source": str(wast)}]
    shell = ("/tmp/java-zero-signals.wasm > /tmp/java-zero-signals.bin; "
             "printf '%s\\n' \"$?\" > /tmp/java-zero-signals-status.txt; "
             "/bin/wast --verbose /tmp/java-zero-signals.wast; exit \"$?\"\n")
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": 103,
                "exitStatus": 0, "files": files,
                "events": [{"after": "# ", "text": shell, "drainTimers": True}]}
    (output / "zero-signals-browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    argv = [str(runner), "--vfs-root", str(REPO / "src/vfs"), "--timeout-ms", "60000"]
    for file in files:
        argv += ["--stage-file", file["path"], format(file["mode"], "o"), file["source"]]
    argv += [str(REPO / "src/vfs/usr/bin/bash"), "--norc"]
    command(argv, input=shell, text=True, cwd=REPO)
    (output / "report.json").write_text(json.dumps({"format": 1,
        "scope": "Zero signal queue over guest libc; VM adapter compiles, no JVM boot/safepoint claim",
        "source_revision": (build / "source/.waste-source-revision").read_text().strip(),
        "patch_fingerprint": (build / "source/.waste-target-patches").read_text().strip(),
        "configure_fingerprint": (config / "waste-configure.inputs").read_text(),
        "native_assertions": 102, "browser_scenario_assertions": 103,
        "idle_queue": "native timeout without exit",
        "artifacts": {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                      for p in [output / "signals.wasm", output / "signals-vm.o"]}}, indent=2) + "\n")


def legacy_public_probe(build, output, args, name):
    """Compile the same public syscall boundary against the actual legacy ABI."""
    config = json.loads((build / "toolchain/compiler.json").read_text())
    # This private legacy probe driver validates executables only.
    config.pop("dso_crt", None)
    config.pop("dso_link_flags", None)
    config["flags"] = [flag for flag in config["flags"] if flag not in {
        "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1", "-D_FILE_OFFSET_BITS=64"}]
    provider = REPO / "src/vfs/lib/libc.so.wasm"
    info = inspect(provider)
    runtime = {identity: signature for identity, signature in config["runtime_imports"].items()
               if identity.startswith("env:")}
    runtime.update(info["imports"])
    runtime["waste_kernel:startup_v1"] = {"params": [], "results": [127]}
    if name == "threads":
        # Deliberately bypass the unavailable public legacy declaration to
        # verify that the engine refuses this exact shared-only raw service.
        runtime["waste_kernel:thread_info_v1"] = {"params": [126, 127, 127], "results": [127]}
    config["provider"], config["runtime_imports"] = str(provider), runtime
    crt = output / "legacy-crt.o"
    compile_crt(args.cc, [*config["flags"], "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS"],
                REPO / "src/aux/libc/waste-crt.c", crt)
    config["crt"] = str(crt)
    allowed = output / "legacy-undefined.txt"
    write_changed(allowed, "\n".join(sorted(set(info["exports"]) |
                  {identity.split(":", 1)[1] for identity in runtime})) + "\n")
    config["link_flags"] = ["-Wl,--allow-undefined-file=" + str(allowed)
        if flag.startswith("-Wl,--allow-undefined-file=") else flag.replace(",--shared-memory", "")
        for flag in config["link_flags"]]
    path = output / "legacy-compiler.json"
    write_changed(path, json.dumps(config, indent=2) + "\n")
    command([sys.executable, PACKAGE / "compiler.py", path, "cc", "-O2", "-std=c11",
             "-Wall", "-Wextra", "-Werror", REPO / "src/engine/test/java-runtime" /
             ("zero-" + name + "-legacy.c"),
             *(["-Wl,--export=reloc_root_data,--export=reloc_self_data"] if name == "lookup" else []),
             "-o", output / "legacy.wasm"], cwd=REPO)


def lookup_got_imports(path):
    reader = Reader(path.read_bytes()[8:])
    result = {}
    while reader.at < len(reader.data):
        kind = reader.byte()
        section = Reader(reader.take(reader.integer()))
        if kind != 2:
            continue
        count = section.integer()
        if count > 1000000:
            raise ValueError("oversized lookup fixture import section")
        for _ in range(count):
            module, name, imported = section.name(), section.name(), section.byte()
            if imported == 0:
                section.integer()
            elif imported == 1:
                section.byte()
                section.limits()
            elif imported == 2:
                section.limits()
            elif imported == 3:
                value_type, mutable = section.byte(), section.byte()
                if module in {"GOT.mem", "GOT.func"}:
                    result[module + ":" + name] = [value_type, mutable]
            elif imported == 4:
                section.byte()
                section.integer()
            else:
                raise ValueError("invalid lookup fixture import kind")
        if section.at != len(section.data):
            raise ValueError("trailing lookup fixture import bytes")
    return result


def lookup_needed_libraries(path):
    reader = Reader(path.read_bytes()[8:])
    result = []
    while reader.at < len(reader.data):
        kind = reader.byte()
        section = Reader(reader.take(reader.integer()))
        if kind or section.name() != "dylink.0":
            continue
        while section.at < len(section.data):
            subtype = section.byte()
            sub = Reader(section.take(section.integer()))
            if subtype == 2:
                count = sub.integer()
                if count > 32:
                    raise ValueError("oversized test dependency record")
                result += [sub.name() for _ in range(count)]
                if sub.at != len(sub.data):
                    raise ValueError("trailing test dependency bytes")
    return result


def lookup_group_providers(build, output, args):
    config = json.loads((build / "toolchain/compiler.json").read_text())
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(config["ld"]).is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")

    def uleb(value):
        encoded = bytearray()
        while True:
            byte = value & 127
            value >>= 7
            encoded.append(byte | (128 if value else 0))
            if not value:
                return bytes(encoded)

    def add_bad_needed(binary, name):
        reader = Reader(binary[8:])
        result = bytearray(binary[:8])
        changed = 0
        while reader.at < len(reader.data):
            kind = reader.byte()
            payload = reader.take(reader.integer())
            if not kind and payload.startswith(b"\x08dylink.0"):
                needed = b"\x01" + uleb(len(name)) + name
                payload += b"\x02" + uleb(len(needed)) + needed
                changed += 1
            result += bytes([kind]) + uleb(len(payload)) + payload
        if changed != 1:
            raise ValueError("group fixture lacks its unique linker-emitted dylink.0 section")
        return result

    audit = {}
    for legacy in (False, True):
        prefix = "legacy-" if legacy else ""
        link_directory = output / (prefix + "group-links")
        link_directory.mkdir(exist_ok=True)
        flags = [flag for flag in config["flags"] if not legacy or flag not in {
            "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1", "-D_FILE_OFFSET_BITS=64"}]
        for role in ["alpha", "beta", "replacement", "declared", "explicit", "failure"]:
            stem = prefix + "group-" + role
            command([args.cc, *flags, "-O2", "-Wall", "-Wextra", "-Werror", "-DWASTE_SHARED_LIBC_IMPORTS", "-DGROUP_" + role.upper(),
                     "-c", REPO / "src/vfs/root/test/system/java-runtime/group-provider.c",
                     "-o", output / (stem + ".o")])
            command([config["ld"], "--shared", "--import-memory", "--import-table", "--export-all",
                     "--allow-undefined", "--soname=group-" + role,
                     *([] if legacy else ["--shared-memory", "--max-memory=4294967296"]),
                     output / (stem + ".o"),
                     *([link_directory / "group-alpha.so.wasm", link_directory / "group-beta.so.wasm"]
                       if role == "declared" else []), "-o", output / (stem + ".wasm")], env=env)
            if role in {"alpha", "beta"}:
                (link_directory / ("group-" + role + ".so.wasm")).write_bytes((output / (stem + ".wasm")).read_bytes())
            info = inspect(output / (stem + ".wasm"))
            if role == "declared" and any(name.startswith(("group-alpha:", "group-beta:")) for name in info["imports"]):
                raise ValueError("declared-only group fixture accidentally uses named provider imports")
            needed = lookup_needed_libraries(output / (stem + ".wasm"))
            if needed != (["group-alpha.so.wasm", "group-beta.so.wasm"] if role == "declared" else []):
                raise ValueError("group fixture lost its linker-emitted dependency order: " + stem)
            audit[stem] = {"imports": info["imports"], "got": lookup_got_imports(output / (stem + ".wasm")),
                           "needed": needed}
        alpha = (output / (prefix + "group-alpha.wasm")).read_bytes()
        (output / (prefix + "group-nul-needed.wasm")).write_bytes(add_bad_needed(alpha, b"group-\0beta"))
        (output / (prefix + "group-empty-needed.wasm")).write_bytes(add_bad_needed(alpha, b""))
    return audit


def lookup_providers(build, output, args):
    got_audit = {}
    config = json.loads((build / "toolchain/compiler.json").read_text())
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(config["ld"]).is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    for legacy in (False, True):
        name = "legacy-provider" if legacy else "provider"
        flags = [flag for flag in config["flags"] if not legacy or flag not in {
            "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1", "-D_FILE_OFFSET_BITS=64"}]
        command([args.cc, *flags, "-O2", "-Wall", "-Wextra", "-Werror", "-c",
                 REPO / "src/engine/test/java-runtime/zero-lookup-provider.c", "-o", output / (name + ".o")])
        # --export-all deliberately promotes hidden data symbols. Keep the
        # provider's public interface explicit and retain TLS metadata as a
        # negative lookup case for the shared profile.
        command([config["ld"], "--shared", "--import-memory", "--import-table",
                 "--export=lookup_add", "--export=root_marker", "--export=lookup_data",
                 *([] if legacy else ["--export=lookup_tls"]), "--allow-undefined",
                 *([] if legacy else ["--shared-memory", "--max-memory=4294967296"]),
                 output / (name + ".o"), "-o", output / (name + ".wasm")], env=env)
        if inspect(output / (name + ".wasm"))["imports"]:
            raise ValueError("the pure lookup provider unexpectedly requires host functions")
        dependencies = {"top": ["left", "right"], "reentrant": ["left", "right"],
                        "failure": ["left", "missing"], "left": ["deep"],
                        "right": ["leaf"], "deep": ["leaf"], "leaf": [], "unrelated": []}
        for role, providers in dependencies.items():
            stem = ("legacy-" if legacy else "") + "scope-" + role
            command([args.cc, *flags, "-O2", "-Wall", "-Wextra", "-Werror",
                     "-DSCOPE_" + role.upper(), "-c",
                     REPO / "src/vfs/root/test/system/java-runtime/lookup-scope-provider.c",
                     "-o", output / (stem + ".o")])
            command([config["ld"], "--shared", "--import-memory", "--import-table",
                     "--export-all", "--allow-undefined",
                     *([] if legacy else ["--shared-memory", "--max-memory=4294967296"]),
                     output / (stem + ".o"), "-o", output / (stem + ".wasm")], env=env)
            expected = {"lookup-scope-" + provider + ":scope_" + provider + "_anchor":
                        {"params": [], "results": [127]} for provider in providers}
            if role == "reentrant":
                expected.update({"libc:dlopen": {"params": [127, 127], "results": [127]},
                                 "libc:dlsym": {"params": [127, 127], "results": [127]},
                                 "libc:dlclose": {"params": [127], "results": [127]}})
            if inspect(output / (stem + ".wasm"))["imports"] != expected:
                raise ValueError("lookup scope fixture has an unexpected provider graph: " + stem)
        for role in ["provider", "rogue", "consumer", "minimal", "breadth", "bad-data", "bad-function"]:
            stem = ("legacy-" if legacy else "") + "reloc-" + role
            command([args.cc, *flags, "-O2", "-Wall", "-Wextra", "-Werror",
                     "-DRELOC_" + ("CONSUMER" if role == "minimal" else role.upper().replace("-", "_")),
                     *(["-DRELOC_MINIMAL"] if role == "minimal" else []), "-c",
                     REPO / "src/vfs/root/test/system/java-runtime/relocation-provider.c",
                     "-o", output / (stem + ".o")])
            command([config["ld"], "--shared", "--import-memory", "--import-table",
                     "--export-all", "--allow-undefined",
                     *([] if legacy else ["--shared-memory", "--max-memory=4294967296"]),
                     output / (stem + ".o"), "-o", output / (stem + ".wasm")], env=env)
            expected = {} if role in {"provider", "rogue"} else {
                ("lookup-scope-top:scope_top_anchor" if role == "breadth" else "reloc-provider:reloc_anchor"):
                    {"params": [], "results": [127]}}
            if inspect(output / (stem + ".wasm"))["imports"] != expected:
                raise ValueError("relocation fixture has an unexpected provider graph: " + stem)
            names = {
                "provider": [], "rogue": [],
                "minimal": ["GOT.mem:reloc_data", "GOT.func:reloc_function"],
                "consumer": ["GOT.mem:reloc_data", "GOT.func:reloc_function", "GOT.mem:reloc_root_data",
                             "GOT.func:reloc_root_function", "GOT.mem:reloc_self_data"],
                "breadth": ["GOT.mem:scope_reloc_data", "GOT.func:scope_breadth"],
                "bad-data": ["GOT.mem:reloc_rogue_only"],
                "bad-function": ["GOT.func:reloc_rogue_function"]
            }[role]
            got_audit[stem] = lookup_got_imports(output / (stem + ".wasm"))
            if got_audit[stem] != {name: [127, 1] for name in names}:
                raise ValueError("relocation fixture no longer exercises its intended GOT imports: " + stem)

    def uleb(value):
        result = bytearray()
        while True:
            byte = value & 0x7f
            value >>= 7
            result.append(byte | (0x80 if value else 0))
            if not value:
                return bytes(result)

    def section(identifier, payload):
        return bytes([identifier]) + uleb(len(payload)) + payload

    def name(value):
        encoded = value.encode()
        return uleb(len(encoded)) + encoded

    header = b"\0asm\x01\0\0\0"
    signature = section(1, b"\x01\x60\x00\x01\x7f")
    dylink = section(0, b"\x08dylink.0\x01\x04\x10\x00\x00\x00")
    base = (header + signature + section(3, b"\x01\x00") +
            section(7, b"\x01" + name("base_value") + b"\x00\x00") +
            section(10, b"\x01\x05\x00\x41\xc9\x00\x0b") + dylink)
    dependency_import = (b"\x01" + name("lookup-base") + name("base_value") +
                         b"\x00\x00")
    dependent = (header + signature + section(2, dependency_import) +
                 section(3, b"\x01\x00") +
                 section(7, b"\x01" + name("dependent_value") + b"\x00\x01") +
                 section(10, b"\x01\x04\x00\x10\x00\x0b") + dylink)
    (output / "lookup-base.wasm").write_bytes(base)
    (output / "lookup-dependent.wasm").write_bytes(dependent)
    return got_audit


PUBLIC_PROBES = {
    "primitives": {"native_assertions": 1043, "browser_assertions": 1044, "legacy": False,
                   "scope": "Actual HotSpot Copy atomic elements and overlap, Wasm code-generation audit and errno-preserving SpinPause scheduler handoff; shared-v1 only, no JVM startup claim"},
    "threads": {"native_assertions": 110, "browser_assertions": 111,
                "scope": "Engine-owned C-stack/TLS/guard metadata, saved peer pointers, full-width identities and ordinary query errors; no JVM boot claim"},
    "errors": {"native_assertions": 118, "browser_assertions": 119,
               "scope": "Engine-checked memory reads, actual Zero SafeFetch and one-argument error-signal core; VM adapter compiles, evaluator fault-to-VM reporting and JVM acceptance remain open"},
    # The production worker also reports the two assertions in spawned WAST
    # children, whose descriptor output is deliberately redirected to /dev/null.
    "spawn": {"native_assertions": 194, "browser_assertions": 197,
              "scope": "Fresh-image engine spawn, copied attributes/actions, PATH, descriptor/signal state, concurrent callers and ordinary errors; scheduling attributes and synchronous-handler spawn remain unavailable"},
    "memory": {"native_assertions": 236, "browser_assertions": 237,
               "scope": "Actual Zero anonymous and file memory backend, sparse upper-half reservations, transactional private/shared anonymous and file replacement with prepared backing and virtual-table growth, descriptor coherence, EOF/child-SIGBUS and shared-tail commit across fork/truncate/unlink; HotSpot file-map replacement/refusal, closed/unlinked backing lifetime and address reuse; live JVM file-heap/NIO acceptance is recorded by separate runtime/browser gates"},
    "tasks": {"native_assertions": 117, "browser_assertions": 118,
              "scope": "Per-real-UID live task admission, fork/pthread accounting and exec inheritance in both libc profiles; no JVM boot claim"},
    "lookup": {"native_assertions": 878, "browser_assertions": 879,
               "scope": "Default/named symbols, breadth-first dependency scopes and global publication groups verified against native ELF, prior global/local providers, relocated data, diamond lifetime and fork/reload isolation in both libc profiles; competing guest dlopen callers share stable handles; broader interposition and resumable loader transactions remain open"},
    "file": {"native_assertions": 156, "browser_assertions": 157,
             "scope": "Public large-file ABI, positional I/O, streams, record locks and allocation; no JVM boot claim"},
    "calendar": {"native_assertions": 135, "browser_assertions": 136,
                 "legacy": "calendar-text", "scope": "Public UTC calendar/UTF-8/TLS ABI; CPU accounting explicitly unavailable; no JVM boot claim"},
    "system": {"native_assertions": 80, "browser_assertions": 81,
               "legacy": "system-identity", "scope": "Guest OS identity and concurrent hostname snapshots; no JVM boot claim"},
    "yield": {"native_assertions": 49, "browser_assertions": 50,
              "scope": "Compiled cooperative scheduler handoff in both libc profiles; no JVM boot claim"},
}


def error_outcomes(output, args):
    outcomes = {}
    for mode, outcome, code, marker in [("fault", "trapped", 127, b"FALT"),
                                         ("exit127", "exited", 127, b"EXIT"),
                                         ("exit", "exited", 70, b"SIGE"),
                                         ("park", "timed_out", 124, b"ERRW")]:
        result = output / (mode + "-result.json")
        result.unlink(missing_ok=True)
        observed = subprocess.run([str(args.runner.absolute()), "--vfs-root", str(REPO / "src/vfs"),
            "--timeout-ms", "2000", "--result-file", str(result), str(output / "errors.wasm"), mode],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
        state = json.loads(result.read_text())
        if observed.returncode != code or observed.stdout != marker or state["outcome"] != outcome:
            raise ValueError("error outcome mismatch: " + mode + ": " + json.dumps(state))
        if mode == "fault" and "unmapped memory access" not in state["diagnostic"]:
            raise ValueError("the original evaluator fault diagnostic was lost")
        if mode == "park" and (not state["timedOut"] or state["exited"]):
            raise ValueError("the error reporter did not retain an interruptible park")
        outcomes[mode] = state
    return outcomes


def public_probes(build, config, args, name):
    selection = PUBLIC_PROBES[name]
    output = build / (name + "-probes")
    output.mkdir(parents=True, exist_ok=True)
    (output / "report.json").unlink(missing_ok=True)
    primitive_audit = {}
    lookup_audit = {}
    lookup_got_audit = {}
    lookup_group_audit = {}
    if name == "lookup":
        lookup_audit = lookup_reference(output / "host-reference")
    if name == "primitives":
        command(["make", "-f", PACKAGE / "probe.mk", "SPEC=" + str(config / "spec.gmk"),
                 "JVM_VARIANT=zero", "WASTE_COPY_VM_OBJECT=" + str(output / "vm-copy.o"),
                 "WASTE_SPIN_VM_OBJECT=" + str(output / "vm-spin.o"), "primitive-objects"], cwd=REPO)
        disassembly = subprocess.check_output([executable("llvm-objdump"), "-d", str(output / "vm-copy.o")], text=True)
        write_changed(output / "copy-disassembly.txt", disassembly)
        for opcode in ["i32.atomic.load8_u", "i32.atomic.store8", "i32.atomic.load16_u", "i32.atomic.store16",
                       "i32.atomic.load", "i32.atomic.store", "i64.atomic.load", "i64.atomic.store"]:
            primitive_audit[opcode] = len(re.findall(r"\b" + re.escape(opcode) + r"\s", disassembly))
        if not all(primitive_audit.values()):
            raise ValueError("atomic Copy object is missing actual Wasm operations: " + json.dumps(primitive_audit))
    if name == "memory":
        command(["make", "-f", PACKAGE / "probe.mk", "SPEC=" + str(config / "spec.gmk"),
                 "JVM_VARIANT=zero", "WASTE_MEMORY_VM_OBJECT=" + str(output / "vm-memory.o"),
                 "memory-object"], cwd=REPO)
    if name == "threads":
        command(["make", "-f", PACKAGE / "probe.mk", "SPEC=" + str(config / "spec.gmk"),
                 "JVM_VARIANT=zero", "WASTE_THREAD_VM_OBJECT=" + str(output / "vm-threads.o"),
                 "thread-object"], cwd=REPO)
    if name == "errors":
        command(["make", "-f", PACKAGE / "probe.mk", "SPEC=" + str(config / "spec.gmk"),
                 "JVM_VARIANT=zero", "WASTE_ERROR_VM_OBJECT=" + str(output / "vm-error.o"),
                 "WASTE_ERROR_SIGNAL_OBJECT=" + str(output / "vm-signals.o"), "error-objects"], cwd=REPO)
    command(["make", "-f", PACKAGE / "probe.mk", "SPEC=" + str(config / "spec.gmk"),
             "JVM_VARIANT=zero", "WASTE_PUBLIC_SOURCE=" + str(
                 REPO / "src/engine/test/java-runtime" / ("zero-" + name + ".cpp")),
             "WASTE_PUBLIC_OUTPUT=" + str(output / (name + ".wasm")),
             "WASTE_PUBLIC_LDFLAGS=" + ("-Wl,--export=reloc_root_data,--export=reloc_self_data" if name == "lookup" else ""),
             "WASTE_PUBLIC_EXTRA_SOURCE=" + (str(REPO / "src/engine/test/java-runtime/zero-file-narrow.cpp") if name == "file" else
                 str(output / "vm-copy.o") if name == "primitives" else
                 str(output / "vm-threads.o") if name == "threads" else
                 str(build / "source/src/hotspot/os/waste/wasteMemory.cpp") if name == "memory" else
                 str(build / "source/src/hotspot/os/waste/safefetch_waste.cpp") if name == "errors" else ""),
             "WASTE_PUBLIC_SECOND_SOURCE=" + (str(build / "source/src/hotspot/os/waste/wasteErrorSignals.cpp") if name == "errors" else
                 str(output / "vm-spin.o") if name == "primitives" else ""),
             "public-probe"], cwd=REPO)
    guest = "java-zero-" + name
    files = [{"path": "/tmp/" + guest + ".wasm", "mode": 0o755,
              "source": str(output / (name + ".wasm"))},
             {"path": "/tmp/" + guest + ".wast", "mode": 0o644,
              "source": str(REPO / "src/vfs/root/test/system/java-runtime" / ("zero-" + name + ".wast"))}]
    if name == "lookup":
        lookup_got_audit = lookup_providers(build, output, args)
        lookup_group_audit = lookup_group_providers(build, output, args)
        files += [{"path": "/tmp/java-zero-lookup.so.wasm", "mode": 0o644, "source": str(output / "provider.wasm")},
                  {"path": "/tmp/java-zero-lookup-legacy.so.wasm", "mode": 0o644, "source": str(output / "legacy-provider.wasm")},
                  {"path": "/tmp/java-zero-lookup-dependent.so.wasm", "mode": 0o644, "source": str(output / "lookup-dependent.wasm")},
                  {"path": "/usr/lib/waste/shared-v1/lookup-base.so.wasm", "mode": 0o644, "source": str(output / "lookup-base.wasm")},
                  {"path": "/usr/lib/lookup-base.so.wasm", "mode": 0o644, "source": str(output / "lookup-base.wasm")}]
        for legacy in (False, True):
            prefix = "legacy-" if legacy else ""
            library_dir = "/usr/lib/" if legacy else "/usr/lib/waste/shared-v1/"
            for role in ["alpha", "beta"]:
                files.append({"path": library_dir + "group-" + role + ".so.wasm", "mode": 0o644,
                              "source": str(output / (prefix + "group-" + role + ".wasm"))})
            for role in ["declared", "explicit", "failure", "replacement", "nul-needed", "empty-needed"]:
                files.append({"path": "/tmp/" + prefix + "group-" + role + ".so.wasm", "mode": 0o644,
                              "source": str(output / (prefix + "group-" + role + ".wasm"))})
            files.append({"path": library_dir + "reloc-provider.so.wasm", "mode": 0o644,
                          "source": str(output / (prefix + "reloc-provider.wasm"))})
            for role in ["rogue", "consumer", "minimal", "breadth", "bad-data", "bad-function", "consumer-later"]:
                files.append({"path": "/tmp/" + prefix + "reloc-" + role + ".so.wasm", "mode": 0o644,
                              "source": str(output / (prefix + "reloc-" + ("consumer" if role == "consumer-later" else role) + ".wasm"))})
            # Each command receives dependencies matching its memory profile.
            for role in ["top", "left", "right", "deep", "leaf"]:
                files.append({"path": library_dir + "lookup-scope-" + role + ".so.wasm",
                              "mode": 0o644, "source": str(output / (prefix + "scope-" + role + ".wasm"))})
        for role in ["top", "unrelated", "reentrant", "failure"]:
            files.append({"path": "/tmp/lookup-scope-" + role + ".so.wasm", "mode": 0o644,
                          "source": str(output / ("scope-" + role + ".wasm"))})
    extra_shell = ""
    if name == "spawn":
        fixtures = REPO / "src/vfs/root/test/system/java-runtime"
        for filename in ["spawn-input.txt", "spawn-invalid.txt", "spawn-script.sh", "spawn-child.wast"]:
            write_changed(output / filename, (fixtures / filename).read_text())
        files += [{"path": "/tmp/java-spawn-path/probe", "mode": 0o755, "source": str(output / "spawn.wasm")},
                  {"path": "/tmp/java-spawn-input", "mode": 0o644, "source": str(output / "spawn-input.txt")},
                  {"path": "/tmp/java-spawn-denied", "mode": 0o644, "source": str(output / "spawn-invalid.txt")},
                  {"path": "/tmp/java-spawn-invalid", "mode": 0o755, "source": str(output / "spawn-invalid.txt")},
                  {"path": "/tmp/java-spawn-script", "mode": 0o755, "source": str(output / "spawn-script.sh")},
                  {"path": "/tmp/java-spawn-child.wast", "mode": 0o644, "source": str(output / "spawn-child.wast")}]
    if name in {"yield", "file", "lookup", "tasks", "memory", "spawn", "errors", "threads"}:
        legacy_public_probe(build, output, args, name)
        files += [{"path": "/tmp/" + guest + "-legacy.wasm", "mode": 0o755,
                   "source": str(output / "legacy.wasm")},
                  {"path": "/tmp/" + guest + "-legacy.wast", "mode": 0o644,
                   "source": str(REPO / "src/vfs/root/test/system/java-runtime" / ("zero-" + name + "-legacy.wast"))}]
        extra_shell = (f"/tmp/{guest}-legacy.wasm > /tmp/{guest}-legacy.bin; "
                       f"printf '%s\\n' \"$?\" > /tmp/{guest}-legacy-status.txt; ")
        if name == "lookup":
            # Both top modules import only named guest providers. Their Wasm
            # memory type must match the command's libc profile.
            for role in ["top", "unrelated", "reentrant", "failure"]:
                files.append({"path": "/tmp/legacy-lookup-scope-" + role + ".so.wasm", "mode": 0o644,
                              "source": str(output / ("legacy-scope-" + role + ".wasm"))})
        extra_wast = "/tmp/" + guest + "-legacy.wast"
    elif selection.get("legacy") is False:
        extra_wast = ""
    else:
        extra_wast = "/root/test/aux/libc/" + selection["legacy"] + ".wast"
    extra_check = f"/bin/wast --verbose {extra_wast} || status=$?; " if extra_wast else ""
    native_wast_paths = {}
    if name == "lookup":
        for suffix in ["", "-legacy"]:
            for mode in ["promotion", "global-order", "relocation", "group"]:
                wast = "zero-lookup" + suffix + "-" + mode + ".wast"
                guest_wast = "/root/test/system/java-runtime/" + wast
                if mode in {"relocation", "group"}:
                    alias = "/tmp/" + wast
                    native_wast_paths[alias] = guest_wast
                    guest_wast = alias
                    files.append({"path": guest_wast, "mode": 0o644,
                                  "source": str(REPO / "src/vfs/root/test/system/java-runtime" / wast)})
                extra_check += (f"/tmp/{guest}{suffix}.wasm {mode} > /tmp/{guest}{suffix}-{mode}.bin; "
                                f"printf '%s\\n' \"$?\" > /tmp/{guest}{suffix}-{mode}-status.txt; "
                                f"/bin/wast --verbose {guest_wast} || status=$?; ")
    shell = (f"status=0; /tmp/{guest}.wasm > /tmp/{guest}.bin; "
             f"printf '%s\\n' \"$?\" > /tmp/{guest}-status.txt; "
             f"{extra_shell}"
             f"/bin/wast --verbose /tmp/{guest}.wast || status=$?; "
             f"{extra_check}"
             "exit \"$status\"\n")
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": selection["browser_assertions"],
                "exitStatus": 0, "files": files,
                "events": [{"after": "# ", "text": shell, "drainTimers": True}]}
    (output / ("zero-" + name + "-browser.json")).write_text(json.dumps(scenario, indent=2) + "\n")
    argv = [str(args.runner.absolute()), "--vfs-root", str(REPO / "src/vfs"), "--timeout-ms", "60000"]
    for file in files:
        if file["path"] in native_wast_paths:
            continue # Use the mounted canonical input within the CLI's staging bound.
        argv += ["--stage-file", file["path"], format(file["mode"], "o"), file["source"]]
    argv += [str(REPO / "src/vfs/usr/bin/bash"), "--norc"]
    native_shell = shell
    for alias, canonical in native_wast_paths.items():
        native_shell = native_shell.replace(alias, canonical)
    command(argv, input=native_shell, text=True, cwd=REPO)
    negative_cases = error_outcomes(output, args) if name == "errors" else {}
    if name == "primitives":
        path = output / "park-result.json"
        path.unlink(missing_ok=True)
        observed = subprocess.run([str(args.runner.absolute()), "--vfs-root", str(REPO / "src/vfs"),
            "--timeout-ms", "2000", "--result-file", str(path), str(output / "primitives.wasm"), "park"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
        state = json.loads(path.read_text())
        if observed.returncode != 124 or observed.stdout != b"SPIN" or state["outcome"] != "timed_out" or state["exited"]:
            raise ValueError("SpinPause did not retain an interruptible guest scheduling loop: " + json.dumps(state))
        negative_cases["park"] = state
    (output / "report.json").write_text(json.dumps({"format": 1,
        "scope": selection["scope"],
        "source_revision": (build / "source/.waste-source-revision").read_text().strip(),
        "patch_fingerprint": (build / "source/.waste-target-patches").read_text().strip(),
        "configure_fingerprint": (config / "waste-configure.inputs").read_text(),
        "native_assertions": selection["native_assertions"], "browser_scenario_assertions": selection["browser_assertions"],
        "negative_cases": negative_cases,
        "primitive_atomic_instructions": primitive_audit,
        "lookup_reference": lookup_audit,
        "lookup_got_imports": lookup_got_audit,
        "lookup_group_imports": lookup_group_audit,
        "artifacts": {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                      for path in [output / (name + ".wasm"), *([output / "legacy.wasm"] if name in {"yield", "file", "lookup", "tasks", "memory", "spawn", "errors", "threads"} else []),
                                   *([output / "provider.wasm", output / "legacy-provider.wasm",
                                      output / "lookup-base.wasm", output / "lookup-dependent.wasm"] if name == "lookup" else []),
                                   *([output / (("legacy-" if legacy else "") + "scope-" + role + ".wasm")
                                      for legacy in (False, True)
                                      for role in ["top", "left", "right", "deep", "leaf", "unrelated", "reentrant", "failure"]] if name == "lookup" else []),
                                   *([output / (("legacy-" if legacy else "") + "reloc-" + role + ".wasm")
                                      for legacy in (False, True)
                                      for role in ["provider", "rogue", "consumer", "minimal", "breadth", "bad-data", "bad-function"]] if name == "lookup" else []),
                                   *([output / (("legacy-" if legacy else "") + "group-" + role + ".wasm")
                                      for legacy in (False, True)
                                      for role in ["alpha", "beta", "replacement", "declared", "explicit", "failure", "nul-needed", "empty-needed"]] if name == "lookup" else []),
                                   *([output / filename for filename in ["spawn-input.txt", "spawn-invalid.txt", "spawn-script.sh", "spawn-child.wast"]] if name == "spawn" else []),
                                   *([output / "vm-memory.o"] if name == "memory" else []),
                                   *([output / "vm-threads.o"] if name == "threads" else []),
                                   *([output / "vm-copy.o", output / "vm-spin.o", output / "copy-disassembly.txt"] if name == "primitives" else []),
                                   *([output / "vm-error.o", output / "vm-signals.o"] if name == "errors" else [])]}}, indent=2) + "\n")


def jvm_link_probe(build, config):
    archive = config / "support/modules_libs/java.base/zero/libjvm.a"
    members = subprocess.check_output([executable("llvm-ar"), "t", str(archive)], text=True).splitlines()
    archive_command = config / "hotspot/variant-zero/libjvm/objs/BUILD_LIBJVM_link.cmdline"
    selected = [Path(arg) for arg in shlex.split(archive_command.read_text()) if arg.endswith(".o")]
    objects = sorted(path.name for path in selected)
    if not members or len(members) != len(set(members)) or sorted(members) != objects:
        raise ValueError("HotSpot archive does not match the full configured object set")
    inventory = hashlib.sha256()
    for path in selected:
        content = path.read_bytes()
        if content[:8] != b"\0asm\x01\0\0\0":
            raise ValueError(f"HotSpot archive input is not a Wasm object: {path}")
        member = subprocess.check_output([executable("llvm-ar"), "p", str(archive), path.name])
        if member != content:
            raise ValueError(f"HotSpot archive contains stale member bytes: {path.name}")
        inventory.update(path.name.encode() + b"\0" + hashlib.sha256(content).digest())
    output = build / "link-probe"
    output.mkdir(parents=True, exist_ok=True)
    source = REPO / "src/engine/test/java-runtime/zero-jvm-link.cpp"
    ffi = build.parent / "ffi/libffi.a"
    java_base = config / "support/modules_libs/java.base"
    jimage = java_base / "libjimage.a"
    zip_archive = java_base / "libzip.a"
    java_archive = java_base / "libjava.a"
    cxx_runtime = REPO / "build/aux/clang/cxx/lib"
    cxx_archives = (cxx_runtime / "libc++.a", cxx_runtime / "libc++abi.a")
    dependencies = (jimage, zip_archive, java_archive, *cxx_archives)
    for dependency in dependencies:
        if not dependency.is_file():
            raise ValueError(f"JNI link dependency archive is missing: {dependency}")
    binary = output / "java-link.wasm"
    binary.unlink(missing_ok=True)
    with (output / "link.log").open("w") as log:
        result = subprocess.run(["make", "-f", str(PACKAGE / "probe.mk"), "SPEC=" + str(config / "spec.gmk"),
            "JVM_VARIANT=zero", "WASTE_JVM_LINK_SOURCE=" + str(source),
            "WASTE_JVM_ARCHIVE=" + str(archive), "WASTE_FFI_ARCHIVE=" + str(ffi),
            "WASTE_JIMAGE_ARCHIVE=" + str(jimage), "WASTE_ZIP_ARCHIVE=" + str(zip_archive),
            "WASTE_JAVA_ARCHIVE=" + str(java_archive),
            "WASTE_CXX_ARCHIVES=" + " ".join(map(str, cxx_archives)),
            "WASTE_JVM_LINK_OUTPUT=" + str(binary), "jvm-link"], cwd=REPO, stdout=log, stderr=subprocess.STDOUT)
    log = (output / "link.log").read_text()
    unresolved = sorted(set(re.findall(r"undefined symbol: ([^\n]+)", log)))
    report = {"format": 1, "scope": "Real JNI_CreateJavaVM/DestroyJavaVM executable link; no Java/image execution claim",
        "archive_members": len(members), "archive_bytes": archive.stat().st_size,
        "archive_sha256": hashlib.sha256(archive.read_bytes()).hexdigest(),
        "archive_command_sha256": hashlib.sha256(archive_command.read_bytes()).hexdigest(),
        "object_inventory_sha256": inventory.hexdigest(), "object_format": "wasm",
        "link_source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
        "link_dependency_archives": {str(path.relative_to(REPO)): {"bytes": path.stat().st_size,
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
            for path in dependencies},
        "ffi_archive_sha256": hashlib.sha256(ffi.read_bytes()).hexdigest(),
        "patch_fingerprint": (build / "source/.waste-target-patches").read_text().strip(),
        "configure_fingerprint": (config / "waste-configure.inputs").read_text(),
        "linked": result.returncode == 0, "status": result.returncode,
        "unresolved_symbols": unresolved, "log": "link.log"}
    if not result.returncode:
        report["executable_sha256"] = hashlib.sha256(binary.read_bytes()).hexdigest()
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"HotSpot archive: {len(members)} objects, {archive.stat().st_size} bytes")
    print(f"JNI link: {'ready' if not result.returncode else 'incomplete'}; {len(unresolved)} unresolved symbols; report: {output / 'report.json'}")
    if result.returncode:
        raise ValueError(f"JNI executable link is incomplete; inspect {output / 'link.log'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["stage", "configure", "hotspot", "link", "image", "probes", "signals", *PUBLIC_PROBES])
    parser.add_argument("--build-dir", type=Path, default=REPO / "build/aux/java")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--ld", default="wasm-ld")
    parser.add_argument("--boot-jdk", type=Path, default=os.environ.get("WASTE_JAVA_BOOT_JDK"))
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    build = output_path(args.build_dir) / "zero"
    pinned = sources()
    source = stage(build, pinned)
    if args.action == "stage":
        return
    boot, tools = boot_tools(args.boot_jdk)
    if not boot or not all(tool["available"] for tool in tools.values()):
        raise ValueError("a complete host boot JDK 21 is required; set WASTE_JAVA_BOOT_JDK")
    tool_dir = toolchain(build, args)
    config = build / "config"
    config.mkdir(parents=True, exist_ok=True)
    features = ["zero", "serialgc", "static-build"] + ["-" + name for name in
        ["compiler1", "compiler2", "g1gc", "parallelgc", "shenandoahgc", "zgc",
         "epsilongc", "jfr", "jvmci", "jvmti", "cds", "services", "management", "vm-structs"]]
    argv = ["bash", source / "configure", "--openjdk-target=wasm32-unknown-waste",
            "--with-conf-name=waste-zero", "--with-boot-jdk=" + str(boot),
            "--with-build-jdk=" + str(boot), "--with-toolchain-type=clang",
            "--with-jvm-variants=zero", "--with-jvm-features=" + ",".join(features),
            "--enable-static-build", "--disable-fallback-linker", "--disable-precompiled-headers",
            "--with-debug-level=release", "--with-native-debug-symbols=none",
            "--enable-headless-only",
            "--with-version-opt=waste", "--with-source-date=" + subprocess.check_output(
                ["git", "-C", str(REPO / pinned["jdk21u"]["path"]), "show", "-s", "--format=%ct",
                 pinned["jdk21u"]["revision"]], text=True).strip(),
            "--with-libffi-include=" + str(build.parent / "ffi/include"),
            "--with-libffi-lib=" + str(build.parent / "ffi"), "--with-freetype=bundled",
            "--with-zlib=bundled", "--with-libjpeg=bundled", "--with-libpng=bundled",
            "--with-lcms=bundled", "--with-harfbuzz=bundled", "--with-cups=no", "--with-alsa=no",
            "--with-fontconfig=no", "--with-num-cores=" + str(args.jobs),
            "CC=" + str(tool_dir / "waste-cc"), "CXX=" + str(tool_dir / "waste-cxx"),
            "AR=" + executable("llvm-ar"), "NM=" + executable("llvm-nm"),
            "STRIP=" + executable("llvm-strip"), "OBJCOPY=" + executable("llvm-objcopy"),
            "OBJDUMP=" + executable("llvm-objdump"),
            "BUILD_CC=" + executable(args.cc), "BUILD_CXX=" + executable(args.cxx)]
    command_text = json.dumps([str(x) for x in argv], indent=2) + "\n"
    write_changed(config / "waste-configure-command.json", command_text)
    inputs = [p for p in PACKAGE.rglob("*") if p.is_file() and p.suffix != ".md"]
    inputs.extend(sdk_inputs())
    inputs += [build / "source/.waste-target-patches", tool_dir / "compiler.json",
               REPO / "src/html-rt/tools/sdk-api-policy.json",
               REPO / "src/vfs/lib/waste/shared-v1/libc.so.wasm", REPO / "src/config.h",
               build.parent / "ffi/libffi.a", build.parent / "ffi/include/ffi.h"]
    host_tools = {}
    for name in [args.cc, args.cxx, args.ld, "llvm-ar", "llvm-nm", "llvm-objcopy"]:
        path = executable(name)
        stat = Path(path).stat()
        host_tools[name] = [path, stat.st_size, stat.st_mtime_ns]
    signature = hashlib.sha256((command_text + fingerprint(inputs) +
                               json.dumps([tools, host_tools], sort_keys=True)).encode()).hexdigest()
    config_stamp = config / "waste-configure.inputs"
    if ((config / "spec.gmk").is_file() and config_stamp.is_file() and
            config_stamp.read_text() == signature):
        print(f"Unchanged configuration: {config}")
    else:
        command(argv, cwd=config)
        config_stamp.write_text(signature)
    if args.action in {"hotspot", "link"}:
        command(["make", "-C", config, "buildtools-hotspot", "java.base-copy",
                 "JOBS=" + str(args.jobs)], cwd=REPO)
        dispatch = build.parent / "ffi/native-dispatch.inc"
        command([executable("python3"), PACKAGE.parent / "ffi/native-dispatch.py",
                 "--modules", config / "jdk/modules", "--source", source,
                 "--boot-jdk", boot, "--output", dispatch], cwd=REPO)
        command(["make", "-C", REPO / "src/aux",
                 "BUILD_DIR=" + str(build.parent.parent), "java-ffi"], cwd=REPO)
        # The generated dispatch is part of libffi.a, which configure records
        # as an input. Refresh that record before compiling HotSpot against it.
        command(argv, cwd=config)
        signature = hashlib.sha256((command_text + fingerprint(inputs) +
                                   json.dumps([tools, host_tools], sort_keys=True)).encode()).hexdigest()
        config_stamp.write_text(signature)
        command(["make", "-C", config, "hotspot-only",
                 "JOBS=" + str(args.jobs)], cwd=REPO)
        if args.action == "link":
            jvm_link_probe(build, config)
    elif args.action == "image":
        cxx_lib = REPO / "build/aux/clang/cxx/lib"
        required_cxx = [cxx_lib / "libc++.a", cxx_lib / "libc++abi.a"]
        missing_cxx = [path for path in required_cxx if not path.is_file()]
        if missing_cxx:
            raise ValueError("build the guest C++ runtime with make -C src/aux clang-cxx first")
        wrapper = config / "waste-jlink"
        wrapper_text = "#!/bin/sh\nexec " + shlex.quote(executable("python3")) + " " + \
            shlex.quote(str(PACKAGE / "jlink.py")) + " --jlink " + \
            shlex.quote(str(boot / "bin/jlink")) + " --work-dir " + \
            shlex.quote(str(build)) + " -- \"$@\"\n"
        write_changed(wrapper, wrapper_text)
        wrapper.chmod(0o755)
        # The target-specific font config is generated from a make fragment;
        # OpenJDK's make dependency graph does not notice when that fragment is
        # replaced in our staged source tree. Compare the generated properties
        # with the staged input, and force regeneration only when it changed.
        fontconfig_source = source / "src/java.desktop/waste/data/fontconfig/fontconfig.properties"
        fontconfig_outputs = config / "support/modules_libs/java.desktop"
        fontconfig_properties = fontconfig_outputs / "fontconfig.properties.src"
        fontconfig_changed = (not fontconfig_properties.is_file() or
                              fontconfig_properties.read_bytes() != fontconfig_source.read_bytes())
        if fontconfig_changed:
            for name in ("fontconfig.properties.src", "fontconfig.bfc"):
                (fontconfig_outputs / name).unlink(missing_ok=True)
        command(["make", "-C", config, "java.base-java", "java.base-libs",
                 "java.desktop-gendata", "java.desktop-libs",
                 "JOBS=" + str(args.jobs)], cwd=REPO)
        exports = waste_java_exports(config)
        print(f"Exporting {len(exports.split()) // 2} static JDK entry points")
        launcher_args = ["JOBS=" + str(args.jobs), "WASTE_CXX_LIB_DIR=" + str(cxx_lib),
                         "WASTE_JAVA_EXPORTS=" + exports]
        make_source = source / "make"
        # The export list is a make variable, not a file prerequisite. Force
        # LauncherCommon.gmk's link recipe to rerun when rebuilding an image,
        # or an older java.wasm can silently survive changes to the static JNI
        # export list.
        command(["make", "-s", "-r", "-R", "-I", make_source / "common",
                 "-B",
                 "SPEC=" + str(config / "spec.gmk"), "MAKE_LOG_FLAGS=-s",
                 "-f", "ModuleWrapper.gmk", "-I", make_source / "common/modules",
                 "-I", make_source / "modules/java.base", "MODULE=java.base",
                 "MAKEFILE_PREFIX=Launcher", *launcher_args], cwd=make_source)
        # jdk-image can relink the launcher after the explicit launcher build,
        # so preserve the same exports through that make invocation as well.
        image_make_args = ["JOBS=" + str(args.jobs),
                           "WASTE_CXX_LIB_DIR=" + str(cxx_lib),
                           "WASTE_JAVA_EXPORTS=" + exports]
        # OpenJDK's JMOD rules track module class directories, whose mtimes can
        # stay unchanged when generated resources change. Recreate the full set
        # when the desktop resource map changes so module hashes stay coherent;
        # otherwise refresh just the previously customized core modules.
        jmod_markers = config / "support/images/jmods"
        if fontconfig_changed:
            for marker in jmod_markers.glob("_create_*.jmod_*marker"):
                marker.unlink()
            command(["make", "-C", config, "jmods", *image_make_args], cwd=REPO)
        else:
            for module in ("java.base", "java.desktop"):
                for marker in jmod_markers.glob(f"_create_{module}.jmod_*marker"):
                    marker.unlink()
            command(["make", "-C", config, "java.base-jmod", "java.desktop-jmod",
                     *image_make_args], cwd=REPO)
        jlink_recipe = config / "support/images/jdk/_jlink_jdk_exec.cmdline"
        if not jlink_recipe.is_file():
            raise ValueError("OpenJDK did not generate the jdk-image jlink recipe")
        recipe = jlink_recipe.read_text().strip().split(" | ", 1)[0]
        jlink_args = shlex.split(recipe)
        if not jlink_args:
            raise ValueError("OpenJDK generated an empty jdk-image jlink recipe")
        # Invoke the generated command through our wrapper even if OpenJDK's
        # execution marker considers an older image current. The wrapper maps
        # the target module metadata for host jlink and restores packaged JMODs.
        jlink_args[0] = str(wrapper)
        # Compress class/resource entries without removing modules or debug
        # information. The full uncompressed lib/modules exceeds GitHub's
        # ordinary Git file limit; libjimage inflates entries as they are read.
        jlink_args.insert(1, "--compress=2")
        shutil.rmtree(config / "images/jdk", ignore_errors=True)
        command(jlink_args, cwd=REPO)
    elif args.action in {"probes", "signals", *PUBLIC_PROBES}:
        command(["make", "-C", config, "buildtools-hotspot", "java.base-copy",
                 "JOBS=" + str(args.jobs)], cwd=REPO)
        if args.action == "probes":
            bootstrap(build, config, args)
        elif args.action == "signals":
            signal_probes(build, config, args)
        else:
            public_probes(build, config, args, args.action)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"WASTE Zero build: {error}")
