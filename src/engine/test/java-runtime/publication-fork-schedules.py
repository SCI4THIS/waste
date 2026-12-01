#!/usr/bin/env python3
"""Force libc provisional-registry publication/fork boundaries and refusal."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[4]
SDK = REPO / "src/vfs"
LIBC = REPO / "src/aux/libc"
INPUTS = SDK / "root/test/system/java-runtime"
sys.dont_write_bytecode = True
sys.path.insert(0, str(LIBC / "tools"))
from shared_libc import rewrite, check_imports

GATE = r'''
#include <stdint.h>
#include <waste/wait.h>
static uint32_t *publication_gate;
static unsigned publication_kind;
void __waste_publication_schedule_set(uint32_t *gate, unsigned kind) {
  publication_gate = gate; publication_kind = kind;
}
unsigned __waste_publication_schedule_waiters(void) {
  return __atomic_load_n(&admissions_mutex._waiters, __ATOMIC_ACQUIRE);
}
void __waste_publication_pause(unsigned kind) {
  uint32_t *gate = publication_gate;
  if (!gate || publication_kind != kind) return;
  __atomic_store_n(gate, 1, __ATOMIC_RELEASE);
  waste_wake_word(gate, 1);
  while (!__atomic_load_n(gate + 1, __ATOMIC_ACQUIRE))
    waste_wait_word(gate + 1, 0, WASTE_WAIT_CLOCK_NONE, 0);
}
'''

HEAP = r'''
void __waste_publication_fail_malloc(unsigned count) { publication_malloc_fail = count; }
uint32_t __waste_publication_live_bytes(void) {
  if (!heap_enter()) return UINT32_MAX;
  uint32_t total = 0, at = (uint32_t)heap_base, end = (uint32_t)program_break;
  while (at < end) {
    uint32_t tag = (uint32_t)ld32((i32)at), size = tag & ~1U;
    if (size < 32 || size > end - at || (size & 15)) { total = UINT32_MAX; break; }
    if (tag & 1) total += size;
    at += size;
  }
  heap_leave(); return total;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--runner", type=Path, default=REPO / "build/cli-rt/wasm")
    parser.add_argument("--stdio", action="store_true")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default=str(REPO / "build/engine/toolchain/usr/bin/wasm-ld"))
    args = parser.parse_args()
    build = args.build_dir.resolve()
    if not build.is_relative_to(REPO / "build") or build == REPO / "build":
        parser.error("outputs must remain under repository build/")
    build.mkdir(parents=True, exist_ok=True)
    (build / "report.json").unlink(missing_ok=True)
    environment = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(args.ld).resolve().is_relative_to(fallback):
        environment["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + environment["LD_LIBRARY_PATH"] if environment.get("LD_LIBRARY_PATH") else "")

    def run(label, argv, required=True, **kwargs):
        result = subprocess.run([str(item) for item in argv], cwd=REPO, env=environment,
                                capture_output=True, text=True, **kwargs)
        (build / (label + ".log")).write_text(result.stdout + result.stderr)
        if required and result.returncode:
            raise ValueError(f"{label}: {result.stdout}{result.stderr}")
        return result

    def replace(source, before, after, count=1):
        if source.count(before) != count:
            raise ValueError("publication boundary changed; review staged instrumentation: " + before)
        return source.replace(before, after, 1)

    declaration = "extern void __waste_publication_pause(unsigned);\n"
    sources = {name: declaration + (LIBC / (name + ".c")).read_text()
               for name in ["environment", "identity", "locale"]}
    source = sources["environment"]
    marker = "  bytes_copy(candidate->text + length + 1, value, c_length(value) + 1);"
    source = replace(source, marker, marker + "\n  __waste_publication_pause(0);")
    marker = "    environment_leave();\n    free(retired);"
    source = replace(source, marker, "    environment_leave();\n    __waste_publication_pause(1);\n    free(retired);", 2)
    marker = "      if (!vector) { errno = ENOMEM; return -1; }\n      continue;"
    source = replace(source, marker, marker.replace("      continue;", "      __waste_publication_pause(2);\n      continue;"))
    sources["environment"] = source
    source = sources["identity"]
    marker = "  return record;\n}\nstatic identity_record *record_publish"
    source = replace(source, marker, "  __waste_publication_pause(4 + kind);\n" + marker)
    marker = "    bytes_copy(copy,hostname,(u32)bytes);"
    source = replace(source, marker, marker + "\n    __waste_publication_pause(7);")
    source = replace(source, "  free(retired);", "  __waste_publication_pause(8);\n  free(retired);")
    sources["identity"] = source
    marker = "  bytes_copy(candidate->text,domain,length+1);"
    sources["locale"] = replace(sources["locale"], marker, marker + "\n  __waste_publication_pause(3);")
    if args.stdio:
        source = declaration + (LIBC / "stdio-streams.c").read_text()
        marker = "  FILE *file = file_create(buffer, capacity, length, flags, -1);"
        source = replace(source, marker, marker + "\n  if (file) __waste_publication_pause(0);")
        marker = "  FILE *file = file_create(buffer, BUFSIZ, 0, flags | FILE_OWN_BUFFER, descriptor);"
        source = replace(source, marker, marker + "\n  if (file) __waste_publication_pause(1);")
        marker = "  int descriptor = stdio_kernel_open(path, options, 0666);\n  if (descriptor < 0) return NULL;"
        source = replace(source, marker, marker + "\n  __waste_publication_pause(2);")
        marker = "  if (!data) goto done;"
        source = replace(source, marker, marker + "\n  __waste_publication_pause(3);")
        marker = "  if (old && old != data) free(old);"
        source = replace(source, marker, "  __waste_publication_pause(4);\n" + marker)
        marker = "  registry_leave();\n  __waste_file_leave(file);\n  file_unpin(file);"
        source = replace(source, marker, "  registry_leave();\n  __waste_publication_pause(5);\n  __waste_file_leave(file);\n  file_unpin(file);")
        source += ('\nFILE *__waste_publication_stream(int descriptor) {\n'
                   '  for (FILE *file = files; file; file = file->next)\n'
                   '    if (file->descriptor == descriptor) return file;\n'
                   '  return NULL;\n}\n')
        sources = {"stdio-streams": source}
    admission = (LIBC / "callback-admission.c").read_text()
    admission = replace(admission, "#endif", GATE + "\n#endif")
    allocator = (LIBC / "allocator.c").read_text()
    marker = "void *malloc(size_t size) {\n"
    allocator = "static unsigned publication_malloc_fail;\n" + replace(allocator, marker,
        marker + "    if (publication_malloc_fail && !--publication_malloc_fail) { set_errno(12); return NULL; }\n") + HEAP
    flags = ["--target=wasm32", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
             "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fPIC", "-nostdinc", "-nostdlib",
             "-isystem", SDK / "usr/include", "-isystem", SDK / "usr/lib/waste/cc/include",
             "-matomics", "-mbulk-memory", "-ftls-model=local-exec", "-DWASTE_SHARED_MEMORY_V1",
             "-DWASTE_WASM", "-DWASTE_SHARED_LIBC", "-DWASTE_POSIX_IO"]
    listing = run("provider-objects", ["make", "-s", "--no-print-directory", "-C", REPO / "src/aux",
        "LIBC_PROFILE=shared-v1", "--eval=.PHONY: waste-publication-schedule-objects\n"
        "waste-publication-schedule-objects:\n\t@printf '%s\\n' $(foreach object,$(LIBC_OBJECTS),\"$(object)\")",
        "waste-publication-schedule-objects"])
    objects = [Path(line) for line in listing.stdout.splitlines()]
    replaced = set(sources) | {"allocator", "callback-admission"}
    if not objects or not all(path.is_file() for path in objects):
        raise ValueError("build shared-v1 libc before staging schedule providers")
    objects = [path for path in objects if not (path.parent.name == "objects" and path.stem in replaced)]
    for name, source in [("allocator", allocator), ("callback-admission", admission)]:
        (build / (name + ".c")).write_text(source)
        run(name + "-compile", [args.cc, *flags, "-I", LIBC, "-c", build / (name + ".c"), "-o", build / (name + ".o")])
        objects.append(build / (name + ".o"))
    for label in ["controlled", "unserialized"]:
        staged = []
        for name, source in sources.items():
            if label == "unserialized":
                if args.stdio:
                    for first, last in [("FILE *waste_fmemopen(", "static int mode_flags("),
                                        ("FILE *fdopen(", "static FILE *fopen_impl("),
                                        ("FILE *fopen(", "static size_t file_write("),
                                        ("int setvbuf(", "void setbuf("),
                                        ("int fclose(", "\nFILE *__waste_publication_stream(")]:
                        begin, end = source.index(first), source.index(last)
                        body = source[begin:end]
                        if body.count("stdio_admission_enter();") != 1 or body.count("stdio_admission_leave(admission);") != 1:
                            raise ValueError("stdio publication admission changed: " + first)
                        body = body.replace("stdio_admission_enter();", "0;").replace("stdio_admission_leave(admission);", "(void)admission;")
                        source = source[:begin] + body + source[end:]
                else:
                    source = source.replace("__waste_fork_admission_enter();", "0;").replace(
                        "__waste_fork_admission_leave(admission);", "(void)admission;")
            prefix = label + "-" + name
            (build / (prefix + ".c")).write_text(source)
            run(prefix + "-compile", [args.cc, *flags, "-I", LIBC, "-c", build / (prefix + ".c"), "-o", build / (prefix + ".o")])
            staged.append(build / (prefix + ".o"))
        run(label + "-link", [args.ld, "--shared", "--shared-memory", "--import-memory", "--import-table",
            "--export-all", "--allow-undefined", "--no-entry", "--max-memory=4294967296",
            *["--export=" + name for name in ["__tls_base", "__tls_size", "__tls_align", "__wasm_init_tls"]],
            *objects, *staged, "-o", build / (label + ".so.wasm")])
    basename = "stdio-publication-fork" if args.stdio else "publication-fork"
    modes = 6 if args.stdio else 9
    assertions = 22 if args.stdio else 20
    run("observer-compile", [args.cc, *flags, "-c", INPUTS / (basename + ".c"), "-o", build / "observer.o"])
    run("crt-compile", [args.cc, *flags, "-DWASTE_SHARED_LIBC_IMPORTS", "-DWASTE_MAIN_TWO_ARGS", "-c",
                        LIBC / "waste-crt.c", "-o", build / "crt.o"])
    run("observer-link", [args.ld, "--shared-memory", "--import-memory", "--import-table", "--export-all",
        "--allow-undefined", "--no-entry", "--max-memory=4294967296", build / "crt.o", build / "observer.o", "-o", build / "raw.wasm"])
    provider = build / "controlled.so.wasm"
    rewrite(build / "raw.wasm", provider, build / "observer.wasm")
    check_imports([build / "observer.wasm"], provider)
    files = [{"path": name, "mode": 420, "source": str(provider)} for name in
             ["/lib/waste/shared-v1/libc.so.wasm", "/usr/lib/waste/shared-v1/libc.so.wasm"]]
    files += [{"path": "/tmp/publication-fork.wasm", "mode": 493, "source": str(build / "observer.wasm")},
              {"path": "/tmp/publication-fork.wast", "mode": 420, "source": str(INPUTS / (basename + ".wast"))}]
    steps = [f'/tmp/publication-fork.wasm {mode} > /tmp/publication-fork.bin; '
             'printf \'%s\\n\' "$?" > /tmp/publication-fork.status; '
             '/bin/wast --verbose /tmp/publication-fork.wast; ' for mode in range(modes)]
    script = "".join(steps) + 'exit "$?"\n'
    scenario = {"fixture": "src/vfs/usr/share/waste/launch.wast", "assertions": assertions * modes + 1, "exitStatus": 0,
                "hostTimeoutMs": 90000, "files": files, "events": [{"after": "# ", "text": script}]}
    (build / "browser.json").write_text(json.dumps(scenario, indent=2) + "\n")
    report = {"scope": f"{modes} {basename} provisional/retired publication schedules, allocation refusal/retry and child heap ownership",
              "native": {}}
    for label in ["controlled", "unserialized"]:
        directory = Path(tempfile.mkdtemp(prefix=label + "-run-", dir=build))
        argv = [args.runner, "--vfs-root", SDK, "--timeout-ms", "60000", "--result-file", directory / "results.json"]
        for file in files:
            source = build / (label + ".so.wasm") if "shared-v1/libc" in file["path"] else file["source"]
            argv += ["--stage-file", file["path"], format(file["mode"], "o"), source]
        result = run(label + "-run", [*argv, SDK / "usr/bin/bash", "--norc"], required=False, input=script, timeout=90)
        passes = result.stdout.count(f"{assertions} PASS, 0 FAIL")
        if (label == "controlled" and (result.returncode or passes != modes)) or (
            label == "unserialized" and (result.returncode != 1 or passes or result.stdout.count("WAST:") != modes)):
            raise ValueError(f"{label} publication schedules: {result.returncode}: {result.stdout}{result.stderr}")
        report["native"][label] = {"results": str(directory / "results.json"), "output": result.stdout}
    paths = [LIBC / (name + ".c") for name in [*sources, "callback-admission", "allocator"]]
    paths += [LIBC / "include/fork-admission.h", INPUTS / (basename + ".c"), INPUTS / (basename + ".wast"), Path(__file__)]
    report["sources"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    artifacts = [*objects, build / "controlled.so.wasm", build / "unserialized.so.wasm", build / "observer.wasm"]
    report["artifacts"] = {str(path.relative_to(REPO)): hashlib.sha256(path.read_bytes()).hexdigest() for path in artifacts}
    report["runner_sha256"] = hashlib.sha256(args.runner.read_bytes()).hexdigest()
    (build / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Registry publication fork schedules and unserialized control passed: {build}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(f"publication fork schedules: {error}")
