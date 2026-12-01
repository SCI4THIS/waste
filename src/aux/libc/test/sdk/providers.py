#!/usr/bin/env python3
"""Check provider selection and fail-closed diagnostics with bounded SDK inputs."""
import json
import contextlib
import importlib.util
import io
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[5]
sys.path.insert(0, str(REPO / "src/html-rt/tools"))
from guest_providers import ProviderError, inspect_sdk, wasm_linker


def main():
    source = REPO / "src/vfs"
    build = REPO / "build/engine/guest-sdk"
    build.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="package-providers-", dir=build) as temporary:
        root = Path(temporary)
        for name in ("lib/libc.so.wasm", "lib/libncurses.so.wasm",
                     "lib/waste/shared-v1/libc.so.wasm"):
            target = root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source / name, target)
        # A small compiled fixture exercises the optional-provider contract
        # without requiring the optional OpenSSL package on every SDK host.
        def compile_crypto(puts_result):
            fixture = root / "crypto.c"
            code = f'''extern {puts_result} fixture_puts(const char *)
__attribute__((import_module("libc"), import_name("puts")));
unsigned char *SHA256(const unsigned char *s, unsigned long n, unsigned char *out) {{
  (void)n; (void)fixture_puts((const char *)s); return out;
}}
'''
            if puts_result == "self":
                code = '''extern unsigned char *imported_sha(const unsigned char *, unsigned long, unsigned char *)
__attribute__((import_module("env"), import_name("SHA256")));
unsigned char *SHA256(const unsigned char *s, unsigned long n, unsigned char *out) {
  return imported_sha(s, n, out);
}
'''
            fixture.write_text(code)
            subprocess.run(["clang", "--target=wasm32", "-O2", "-c", str(fixture),
                            "-o", str(root / "crypto.o")], check=True)
            linker, env = wasm_linker(REPO)
            subprocess.run([linker, "--no-entry", "--allow-undefined", "--export=SHA256",
                            str(root / "crypto.o"), "-o", str(root / "lib/libcrypto.so.wasm")],
                           check=True, env=env)
        compile_crypto("int")
        selected = root / "selected-providers"
        shutil.copytree(root / "lib", selected / "lib")
        header = root / "usr/include/openssl/sdk-probe.h"
        header.parent.mkdir(parents=True)
        text = """int puts(const char *);
unsigned char *SHA256(const unsigned char *, unsigned long, unsigned char *);
struct sdk_in6_addr { unsigned char bytes[16]; };
extern const struct sdk_in6_addr in6addr_any;
int OSSL_provider_init(const void *, const void *, const void **, void **);
"""
        header.write_text(text)
        manifest = {"headers": [{"role": "sdk-public", "path": "/usr/include/openssl/sdk-probe.h"}]}
        cases = []
        for profile in ("legacy", "shared-v1"):
            report = inspect_sdk(REPO, root, manifest, profile=profile)
            assert report["profile"] == profile
            assert report["functions"]["SHA256"]["provider"] == "libcrypto"
            assert report["functions"]["OSSL_provider_init"]["provider"] == "application-defined hook"
            assert report["variables"]["in6addr_any"]["provider"].startswith("guest-libc data address")
            assert report["providers"]["guest-libc"]["path"].endswith(
                "lib/libc.so.wasm" if profile == "legacy" else "lib/waste/shared-v1/libc.so.wasm")
            cases.append(profile)

        def rejected(stage, diagnostic):
            try:
                inspect_sdk(REPO, root, manifest)
            except ProviderError as error:
                assert error.report["stage"] == stage, error
                assert any(diagnostic in item for item in error.report["errors"]), error
                cases.append(diagnostic)
            else:
                raise AssertionError(f"invalid provider accepted: {diagnostic}")

        header.write_text(text.replace("unsigned char *SHA256", "double SHA256"))
        rejected("signature", "Wasm signature mismatch: env:SHA256")
        header.write_text(text.replace("const void *, const void *,", "const void *,"))
        rejected("signature", "Wasm signature mismatch: env:OSSL_provider_init")
        header.write_text(text)
        (root / "lib/libcrypto.so.wasm").unlink()
        rejected("provider", "unprovided declaration: SHA256")

        # A declared crypto export is insufficient if its named dependency has
        # an incompatible ABI. The library and header still agree on SHA256.
        compile_crypto("double")
        rejected("dependency", "libcrypto dependency signature mismatch: libc:puts")
        compile_crypto("self")
        rejected("dependency", "libcrypto dependency signature mismatch: env:SHA256")

        # Missing candidate providers must not silently come from the working
        # checkout. Header staging can instead select that provider tree.
        (root / "lib/libc.so.wasm").unlink()
        try:
            inspect_sdk(REPO, root, manifest)
        except FileNotFoundError:
            cases.append("missing candidate libc")
        else:
            raise AssertionError("missing candidate libc borrowed the checkout provider")
        report = inspect_sdk(REPO, root, manifest, provider_root=selected)
        assert report["functions"]["SHA256"]["provider"] == "libcrypto"
        cases.append("explicit staging provider tree")
        sdk = root / "usr/share/waste/sdk.json"
        sdk.parent.mkdir(parents=True)
        sdk.write_text(json.dumps(dict(manifest, abi={})))
        output = root / "cli-report.json"
        output.write_text('{"status":"verified"}\n')
        spec = importlib.util.spec_from_file_location("sdk_audit_cli",
            REPO / "src/html-rt/tools/audit-guest-providers.py")
        cli = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cli)
        with patch.object(cli.vfs, "ROOT", root), patch.object(sys, "argv",
                ["audit-guest-providers.py", "--output", str(output)]), contextlib.redirect_stderr(io.StringIO()):
            assert cli.main() == 1
        assert json.loads(output.read_text())["status"] == "failed"
        assert json.loads(output.read_text())["stage"] == "input"
        cases.append("failed CLI replaces stale success report")
    (build / "package-provider-tests.json").write_text(json.dumps({"passed": cases}, indent=2) + "\n")
    print(f"Guest SDK package providers: {len(cases)} profile/signature/dependency/isolation checks passed")


if __name__ == "__main__":
    main()
