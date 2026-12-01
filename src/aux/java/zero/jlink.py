#!/usr/bin/env python3
"""Run host jlink for a custom WASTE target module set."""
from __future__ import annotations

import argparse
from io import BytesIO
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile


def patch_class(data: bytes, source: bytes, target: bytes,
               strip_module_hashes: bool = False) -> bytes:
    if data[:4] != b"\xca\xfe\xba\xbe":
        raise ValueError("invalid module-info class")
    count = int.from_bytes(data[8:10], "big")
    at = 10
    output = bytearray(data[:10])
    utf8: dict[int, bytes] = {}
    index = 1
    changed = False
    while index < count:
        tag = data[at]
        output.append(tag)
        at += 1
        if tag == 1:
            size = int.from_bytes(data[at:at + 2], "big")
            at += 2
            value = data[at:at + size]
            at += size
            utf8[index] = value
            if value == source:
                value = target
                changed = True
            output.extend(len(value).to_bytes(2, "big"))
            output.extend(value)
        else:
            sizes = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2,
                     9: 4, 10: 4, 11: 4, 12: 4, 15: 3, 16: 2,
                     17: 4, 18: 4, 19: 2, 20: 2}
            size = sizes.get(tag)
            if size is None:
                raise ValueError(f"unsupported class constant tag {tag}")
            output.extend(data[at:at + size])
            at += size
            if tag in (5, 6):
                index += 1
        index += 1
    output.extend(data[at:])
    if not changed:
        raise ValueError("module-info has no WASTE target platform")
    if strip_module_hashes:
        # Class level ModuleHashes is optional integrity metadata. jlink checks
        # it against staged JMOD bytes, which necessarily change when a custom
        # ModuleTarget is translated for the host image builder.
        class_start = len(output) - (len(data) - at)
        # Skip class header, interfaces, fields and methods to the class attrs.
        pos = class_start + 6
        interfaces = int.from_bytes(output[pos:pos + 2], "big")
        pos += 2 + interfaces * 2
        for _ in range(2):
            members = int.from_bytes(output[pos:pos + 2], "big")
            pos += 2
            for _ in range(members):
                pos += 6
                attributes = int.from_bytes(output[pos:pos + 2], "big")
                pos += 2
                for _ in range(attributes):
                    size = int.from_bytes(output[pos + 2:pos + 6], "big")
                    pos += 6 + size
        attribute_count_at = pos
        attributes = int.from_bytes(output[pos:pos + 2], "big")
        pos += 2
        retained = []
        for _ in range(attributes):
            start = pos
            name_index = int.from_bytes(output[pos:pos + 2], "big")
            size = int.from_bytes(output[pos + 2:pos + 6], "big")
            pos += 6 + size
            if utf8.get(name_index) != b"ModuleHashes":
                retained.append(output[start:pos])
        prefix = bytearray(output[:attribute_count_at])
        stripped = bytes(prefix) + len(retained).to_bytes(2, "big") + b"".join(retained)
        output = bytearray(stripped)
    return bytes(output)


def patch_jmod(source: Path, destination: Path, from_target: bytes,
               to_target: bytes, strip_module_hashes: bool = False) -> None:
    with zipfile.ZipFile(source) as original:
        entries = [(info, original.read(info.filename)) for info in original.infolist()]
    archive = BytesIO()
    with zipfile.ZipFile(archive, "w") as patched:
        for info, data in entries:
            if info.filename == "classes/module-info.class":
                data = patch_class(data, from_target, to_target,
                                   strip_module_hashes)
            patched.writestr(info, data)
    destination.write_bytes(b"JM\x01\x00" + archive.getvalue())


def rewrite_release(image: Path) -> None:
    release = image / "release"
    if not release.is_file():
        return
    lines = release.read_text().splitlines()
    values = {line.split("=", 1)[0]: line.split("=", 1)[1]
              for line in lines if "=" in line}
    values["OS_NAME"] = '"Waste"'
    values["OS_ARCH"] = '"wasm32"'
    release.write_text("\n".join(f"{key}={value}" for key, value in values.items()) + "\n")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--jlink", required=True, type=Path)
    parser.add_argument("--work-dir", required=True, type=Path)
    parser.add_argument("--module-roots",
                        help="replace the generated add-modules list with reviewed roots")
    args, command = parser.parse_known_args()
    if command and command[0] == "--":
        command = command[1:]
    module_path_at = command.index("--module-path") + 1
    module_path = Path(command[module_path_at])
    original_module_path = module_path
    output = Path(command[command.index("--output") + 1])
    packaged_path = None
    if "--keep-packaged-modules" in command:
        packaged_at = command.index("--keep-packaged-modules")
        packaged_path = Path(command[packaged_at + 1])
        # The host jlink implementation inspects packaged module targets using
        # its own OS enum. Retain the target JMODs by copying them after linking
        # instead of asking host jlink to process the custom WASTE target.
        del command[packaged_at:packaged_at + 2]
    # OpenJDK's generated root list contains the same modules as this target
    # module path, but the host jlink parses the explicit list against its
    # platform metadata. Treat every staged target module as a root instead.
    if "--add-modules" in command:
        command[command.index("--add-modules") + 1] = (
            args.module_roots if args.module_roots else "ALL-MODULE-PATH")
    if not module_path.is_dir():
        raise ValueError(f"jlink module path is missing: {module_path}")

    args.work_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="jlink-modules-", dir=args.work_dir) as temporary:
        staged = Path(temporary) / "jmods"
        staged.mkdir()
        for jmod in module_path.glob("*.jmod"):
            patch_jmod(jmod, staged / jmod.name, b"waste-wasm32",
                       b"linux-aarch64", jmod.name == "java.base.jmod")
        command[module_path_at] = str(staged)
        subprocess.run([str(args.jlink), *command], check=True)

    rewrite_release(output)
    if packaged_path is not None and packaged_path.is_dir():
        for jmod in original_module_path.glob("*.jmod"):
            shutil.copy2(jmod, packaged_path / jmod.name)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, subprocess.CalledProcessError, zipfile.BadZipFile) as error:
        raise SystemExit(f"WASTE jlink: {error}")
