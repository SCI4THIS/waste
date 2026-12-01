#!/usr/bin/env python3
"""Check large-file header layouts and actual imports in both installed profiles."""
from pathlib import Path
import json
import os
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
REPO = Path(__file__).resolve().parents[5]
sys.path.insert(0, str(REPO / "src/html-rt/tools"))
import guest_sdk
from wasm_signatures import inspect


def main():
    root = REPO / "src/vfs"
    output = REPO / "build/engine/guest-sdk/large-file"
    output.mkdir(parents=True, exist_ok=True)
    linker = shutil.which("wasm-ld") or str(REPO / "build/engine/toolchain/usr/bin/wasm-ld")
    env = os.environ.copy()
    fallback = REPO / "build/engine/toolchain/usr"
    if Path(linker).is_relative_to(fallback):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    reports = []
    for shared in (False, True):
        provider = root / ("lib/waste/shared-v1/libc.so.wasm" if shared else "lib/libc.so.wasm")
        exports = inspect(provider)["exports"]
        for bits in (32, 64):
            for reverse in (False, True):
                headers = ["sys/types.h", "stdio.h", "unistd.h", "fcntl.h", "sys/stat.h", "limits.h"]
                if reverse:
                    headers.reverse()
                functions = ["lseek", "pread", "pwrite", "ftruncate", "fseeko", "ftello", "fcntl", "posix_fallocate", "posix_fadvise", "vfzprintf", "vzprintf"]
                source = "".join(f"#include <{header}>\n" for header in headers)
                source += f'''_Static_assert(sizeof(off_t)=={bits // 8}, "selected off_t");
_Static_assert(sizeof(off64_t)==8, "explicit wide offset");
_Static_assert(sizeof(long)==4 && sizeof(struct stat)==128, "stable wasm32 ABI");
_Static_assert(PATH_MAX==WASTE_PATH_MAX_BYTES && PATH_MAX==256, "pathname ABI");
_Static_assert(sizeof(struct flock)=={32 if bits == 64 else 16}, "selected flock");
_Static_assert(offsetof(struct flock,l_start)=={8 if bits == 64 else 4}, "lock start");
_Static_assert(offsetof(struct flock,l_len)=={16 if bits == 64 else 8}, "lock length");
_Static_assert(offsetof(struct flock,l_pid)=={24 if bits == 64 else 12}, "lock pid");
_Static_assert(sizeof(struct flock64)==32, "explicit wide flock");
_Static_assert(__builtin_types_compatible_p(__typeof__(&lseek),off_t (*)(int,off_t,int)), "seek prototype");
void abi(void) {{ void (*volatile refs[])(void) = {{'''
                source += ",".join(f"(void (*)(void)){name}" for name in functions) + "}; (void)refs; }\n"
                name = f"{'shared' if shared else 'legacy'}-{bits}-{'reverse' if reverse else 'forward'}"
                binary = output / (name + ".wasm")
                flags = ["-DWASTE_SHARED_MEMORY_V1", "-matomics", "-mbulk-memory"] if shared else []
                subprocess.run(["clang", "--target=wasm32", "-std=c11", "-Werror", "-fno-builtin",
                    "-nostdlib", "-D_FILE_OFFSET_BITS=" + str(bits), *flags, *guest_sdk.include_flags(root),
                    "-x", "c", "-", "-fuse-ld=" + linker, "-Wl,--no-entry,--allow-undefined,--export=abi",
                    "-o", str(binary)], input=source, text=True, check=True, env=env)
                imports = inspect(binary)["imports"]
                expected = {name + "64" if bits == 64 or name in {"vfzprintf", "vzprintf"}
                            else name for name in functions}
                assert set(imports) == {"env:" + name for name in expected}, (name, imports)
                for identity, signature in imports.items():
                    symbol = identity.removeprefix("env:")
                    assert exports.get(symbol) == signature, (name, symbol, signature, exports.get(symbol))
                reports.append({"profile": name, "imports": imports})
    (output / "report.json").write_text(json.dumps(reports, indent=2) + "\n")
    print("Large-file ABI: 8 profile/include-order combinations; layouts, C types and actual provider signatures pass")


if __name__ == "__main__":
    main()
