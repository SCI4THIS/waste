"""Declaration/provider compatibility checks for the current guest profile.

Availability is distinct from semantic conformance. Shared guest-adapter
signatures and browser capabilities are described by the adapter policy;
compiled providers are inspected directly.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import guest_sdk
import wasm_signatures


class ProviderError(ValueError):
    """Retain every diagnostic without putting thousands on a terminal line."""
    def __init__(self, stage, errors, report):
        self.report = dict(report, status="failed", stage=stage, errors=errors)
        visible = errors[:12]
        detail = "; ".join(visible)
        if len(errors) > len(visible):
            detail += f"; ... {len(errors) - len(visible)} further diagnostics"
        super().__init__(f"SDK {stage} gate ({len(errors)} errors): {detail}")


def wasm_linker(repo):
    """Use the selected linker, including the staged toolchain's libraries."""
    linker = os.environ.get("WASM_LD") or shutil.which("wasm-ld")
    fallback = repo / "build/engine/toolchain/usr"
    if not linker:
        linker = str(fallback / "bin/wasm-ld")
    env = os.environ.copy()
    if Path(linker).resolve().is_relative_to(fallback.resolve()):
        env["LD_LIBRARY_PATH"] = str(fallback / "lib") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    return linker, env


def inspect_sdk(repo, root, manifest, library=None, provider_root=None, profile="legacy"):
    policy = guest_sdk.api_policy()
    review = policy["browser_adapter_review"]
    # A staged header installation selects its provider tree explicitly. An
    # installed/candidate tree must never borrow a missing library from src/vfs.
    provider_root = provider_root or root
    if profile not in ("legacy", "shared-v1"):
        raise ValueError(f"unknown SDK provider profile: {profile}")
    libc = provider_root / ("lib/libc.so.wasm" if profile == "legacy" else
                            "lib/waste/shared-v1/libc.so.wasm")
    library = library or provider_root / "lib/libncurses.so.wasm"
    modules = {"guest-libc": (libc, wasm_signatures.inspect(libc)),
               "ncurses": (library, wasm_signatures.inspect(library))}
    headers = sorted(e["path"].removeprefix("/usr/include/") for e in manifest["headers"]
                     if e["role"] in ("sdk-public", "sdk-ncurses")
                     and e["path"] != "/usr/include/waste/ncurses/curses.h")
    for package in policy.get("package_providers", []):
        if not any(header.startswith(package["headers"]) for header in headers):
            continue
        path = provider_root / package["path"].lstrip("/")
        if path.is_file():
            modules[package["name"]] = (path, wasm_signatures.inspect(path))
    providers = [(name, module["exports"]) for name, (_, module) in modules.items()]
    providers.append(("browser-env", review["signatures"]))
    report = dict(format=1, profile=profile, functions={}, variables={},
                  providers={name: {"path": str(path), "sha256": guest_sdk.sha(path)}
                             for name, (path, _) in modules.items()})
    command = ["clang", "--target=wasm32", "-std=c11", "-fno-builtin", "-Werror",
               "-Wno-deprecated-declarations",
               *guest_sdk.include_flags(root)]
    if profile == "shared-v1":
        command.append("-DWASTE_SHARED_MEMORY_V1")
    functions, variables = {}, {}
    report.update(functions=functions, variables=variables)
    for header in headers:
        ast = subprocess.run(command + ["-x", "c", "-Xclang", "-ast-dump=json", "-fsyntax-only", "-"],
                             input=f"#include <{header}>\n", text=True, capture_output=True, check=True)

        def walk(node):
            kind = node.get("kind")
            if kind in ("FunctionDecl", "VarDecl") and not node.get("isImplicit"):
                if kind == "FunctionDecl" or node.get("storageClass") == "extern":
                    name = node["name"]
                    unavailable = any(c.get("kind") == "UnavailableAttr" for c in node.get("inner", []))
                    inline = kind == "FunctionDecl" and node.get("storageClass") == "static" and any(
                        c.get("kind") == "CompoundStmt" for c in node.get("inner", []))
                    table = functions if kind == "FunctionDecl" else variables
                    entry = table.setdefault(name, dict(type=node["type"]["qualType"], headers=[],
                                                       unavailable=unavailable, inline=inline))
                    if entry["unavailable"] != unavailable:
                        raise ValueError(f"inconsistent availability: {name}")
                    if header not in entry["headers"]:
                        entry["headers"].append(header)
            for child in node.get("inner", []):
                walk(child)

        walk(json.loads(ast.stdout))
    unavailable = guest_sdk.unavailable_policy()
    stubs = {name: e["behavior"] for e in policy["compatibility_stubs"] for name in e["names"].split()}
    errors = []
    for name, entry in functions.items():
        category = next((category for header, category in (
            ("curses.h", "ncurses"), ("term.h", "ncurses"), ("unctrl.h", "ncurses"),
            ("locale.h", "locale"), ("langinfo.h", "locale"),
            ("wchar.h", "wide_characters"), ("wctype.h", "wide_characters"), ("uchar.h", "wide_characters"),
            ("stdio.h", "stdio"), ("stdio_ext.h", "stdio"), ("pthread.h", "threads"), ("waste/thread.h", "threads"),
            ("netdb.h", "network"), ("sys/socket.h", "network"), ("arpa/inet.h", "network"),
            ("signal.h", "signals"),
            ("setjmp.h", "non_local_jumps"),
            ("sys/random.h", "randomness"),
            ("dlfcn.h", "dynamic_loading"), ("sys/mman.h", "mapping"), ("waste/memory.h", "mapping"),
            ("spawn.h", "processes"), ("sys/wait.h", "processes"), ("waste/process.h", "processes"),
            ("waste/wait.h", "word_waits"),
            ("waste/scalar-call.h", "scalar_calls"),
            ("sys/resource.h", "resources"),
            ("dirent.h", "filesystem"), ("sys/stat.h", "filesystem"), ("fcntl.h", "filesystem"))
            if header in entry["headers"]), "default")
        entry["capability_note"] = policy["capability_notes"][category]
        if any(header.startswith("openssl/") for header in entry["headers"]):
            entry["capability_note"] = policy["capability_notes"]["openssl"]
        if name in ("getenv", "secure_getenv", "setenv", "unsetenv"):
            entry["capability_note"] = policy["capability_notes"]["environment"]
        if name in ("getuid", "geteuid", "getgid", "getegid", "setuid", "setgid", "getgroups", "setgroups"):
            entry["capability_note"] = policy["capability_notes"]["credentials"]
        if name in ("gethostname", "uname"):
            entry["capability_note"] = policy["capability_notes"]["hostname"]
        if name == "sched_yield":
            entry["capability_note"] = policy["capability_notes"]["scheduling"]
        if name in ("lseek", "lseek64", "pread", "pread64", "pwrite", "pwrite64",
                    "ftruncate", "ftruncate64", "fcntl64", "fseeko64", "ftello64",
                    "posix_fallocate", "posix_fallocate64", "posix_fadvise", "posix_fadvise64",
                    "vfzprintf64", "vzprintf64"):
            entry["capability_note"] = policy["capability_notes"]["file_offsets"]
        if name == "getdtablesize":
            entry["capability_note"] = policy["capability_notes"]["resources"]
        if name in ("getpwuid", "getpwnam", "getpwuid_r", "getpwnam_r", "getpwent", "setpwent", "endpwent",
                    "getgrgid", "getgrnam", "getgrent", "getgrouplist", "setgrent", "endgrent",
                    "getservent", "setservent", "endservent"):
            entry["capability_note"] = policy["capability_notes"]["accounts"]
        if name in ("rand", "srand", "arc4random", "getentropy"):
            entry["capability_note"] = policy["capability_notes"]["randomness"]
        if name in ("gmtime", "gmtime_r", "localtime", "localtime_r", "localtime_rz",
                    "mktime", "mktime_z", "tzalloc", "tzfree", "tzset", "strftime", "strftime_z",
                    "ctime", "ctime_r", "asctime", "asctime_r", "wcsftime"):
            entry["capability_note"] = policy["capability_notes"]["calendar"]
        if name in ("wcstombs", "wcsrtombs", "__ctype_get_mb_cur_max"):
            entry["capability_note"] = policy["capability_notes"]["wide_characters"]
        if name == "times":
            entry["capability_note"] = policy["capability_notes"]["clocks"]
        if name in ("strtok", "strtok_r", "strerror", "strerror_r", "strsignal", "gai_strerror", "tgoto"):
            entry["capability_note"] = policy["capability_notes"]["scratch"]
        if entry["unavailable"]:
            if name not in unavailable:
                errors.append(f"unreviewed unavailable declaration: {name}")
            entry.update(provider="unavailable", reason=unavailable.get(name))
        elif entry["inline"]:
            entry["provider"] = "header-inline"
        elif name in policy.get("application_hooks", {}):
            hook = policy["application_hooks"][name]
            entry.update(provider="application-defined hook", wasm=hook["signature"],
                         capability_note=hook["reason"])
        else:
            matches = [(role, symbols[name]) for role, symbols in providers if name in symbols]
            if name in review["prefer_over_module"]:
                matches = [("browser-env", review["signatures"][name])]
            if not matches:
                errors.append(f"unprovided declaration: {name}")
            else:
                entry.update(provider=matches[0][0], wasm=matches[0][1])
        if name in stubs:
            entry["compatibility_stub"] = stubs[name]
    # Data addresses are linker relocations, not function imports. Only the
    # CRT/shared-libc stream pointers and reviewed exported data belong to
    # this profile; never silently accept wasm-ld's address-zero fixup.
    globals_ = set(modules["guest-libc"][1]["globals"])
    ncurses_globals = set(modules["ncurses"][1]["globals"])
    for name, entry in variables.items():
        if entry["unavailable"] and name in ("optarg", "optind", "opterr", "optopt",
                                             "error_message_count", "error_print_progname"):
            entry.update(provider="unavailable", reason="Package-owned gnulib state")
        elif name in ("stdin", "stdout", "stderr") and name in globals_:
            entry["provider"] = "guest-libc/CRT stream pointer (requires link relocation)"
        elif name in policy.get("libc_data", []) and name in globals_:
            entry["provider"] = "guest-libc data address (requires link relocation)"
            if name == "environ":
                entry["capability_note"] = policy["capability_notes"]["environment"]
        elif name in ncurses_globals:
            entry["provider"] = "ncurses data address (requires link relocation)"
        else:
            errors.append(f"unprovided variable: {name}")
    if errors:
        raise ProviderError("provider", errors, report)
    source = "".join(f"#include <{h}>\n" for h in headers)
    refs = sorted(name for name, entry in functions.items() if not entry["unavailable"])
    source += "void (*sdk_api_refs[])(void) = {\n" + ",\n".join(
        f"(void (*)(void))({name})" for name in refs) + "\n};\n"
    probe_root = repo / "build/engine/guest-sdk"
    probe_root.mkdir(parents=True, exist_ok=True)
    linker, link_env = wasm_linker(repo)
    with tempfile.TemporaryDirectory(prefix="providers-", dir=probe_root) as temporary:
        binary = Path(temporary) / "references.wasm"
        object_file = Path(temporary) / "references.o"
        subprocess.run(command + ["-x", "c", "-O0", "-c", "-", "-o", str(object_file)],
                       input=source, text=True, check=True)
        subprocess.run([linker, "--no-entry", "--allow-undefined", "--export=sdk_api_refs",
                        str(object_file), "-o", str(binary)], check=True, env=link_env)
        imports = wasm_signatures.inspect(binary)["imports"]
    for key, signature in imports.items():
        module, name = key.split(":", 1)
        entry = functions.get(name)
        if module != "env" or not entry or entry.get("wasm") != signature:
            errors.append(f"Wasm signature mismatch: {key}: declaration {signature}, provider {entry}")
    for name in refs:
        if functions[name]["provider"] != "header-inline" and "env:" + name not in imports:
            errors.append(f"missing declaration signature probe: {name}")
    if errors:
        raise ProviderError("signature", errors, report)
    # Check the configured DSO's actual dependencies as well as its exports.
    # Internal libc accessor functions have no public declarations but still
    # require an exact compiled provider, never a name-only allowance.
    namespaces = {"libc": modules["guest-libc"][1]["exports"],
                  "libncurses": modules["ncurses"][1]["exports"]}
    for package in policy.get("package_providers", []):
        if package["name"] in modules:
            namespaces[package["namespace"]] = modules[package["name"]][1]["exports"]
    for role, (_, module_info) in modules.items():
        if role == "guest-libc":
            continue  # Its private kernel imports are checked by the runtime gates.
        for key, signature in module_info["imports"].items():
            module, name = key.split(":", 1)
            if module == "env":
                matches = [symbols[name] for provider, symbols in providers
                           if provider != role and name in symbols]
                if name in review["prefer_over_module"]:
                    matches = [review["signatures"][name]]
            else:
                symbols = namespaces.get(module, {})
                matches = [symbols[name]] if name in symbols else []
            if not matches or matches[0] != signature:
                errors.append(f"{role} dependency signature mismatch: {key}")
    if errors:
        raise ProviderError("dependency", errors, report)
    report.update(status="verified partial guest ABI; not C/POSIX conformance",
                  removed_package_apis=sorted(set(unavailable) - set(functions)))
    # Preserve the existing digest keys for consumers of the original report.
    report["providers"].update(libc_sha256=guest_sdk.sha(libc), ncurses_sha256=guest_sdk.sha(library))
    return report
