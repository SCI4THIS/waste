#!/usr/bin/env python3
"""Stage the runtime files for the WASTE OpenJDK Zero package."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import tempfile

REPO = Path(__file__).resolve().parents[3]


def under_build(path: Path) -> Path:
    path = path.resolve()
    build = (REPO / "build").resolve()
    if not path.is_relative_to(build) or path == build:
        raise ValueError("Java package outputs must be inside repository build/")
    return path


def stage(image: Path, launcher: Path, output: Path) -> None:
    image = image.resolve()
    launcher = launcher.resolve()
    if not image.is_dir():
        raise ValueError(f"JDK runtime image does not exist: {image}")
    if not launcher.is_file():
        raise ValueError(f"WASTE Java launcher does not exist: {launcher}")
    output = under_build(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = Path(tempfile.mkdtemp(prefix=".java-package-", dir=output.parent))
    try:
        runtime = temporary / "usr/lib/jvm/waste-openjdk-21"
        runtime.mkdir(parents=True)
        for source in sorted(image.rglob("*")):
            relative = source.relative_to(image)
            if not relative.parts or relative.parts[0] not in {"lib", "conf", "legal", "release"}:
                continue
            if source.is_symlink():
                if source.suffix in {".a", ".symbols"}:
                    continue
                resolved = source.resolve(strict=True)
                if not resolved.is_relative_to(image.parent):
                    raise ValueError(f"JDK image symlink escapes the staged build: {source}")
                source = resolved
            if source.is_dir():
                continue
            if not source.is_file():
                raise ValueError(f"JDK image contains a non-regular file: {source}")
            if source.suffix in {".a", ".symbols"} or source.name == "src.zip":
                continue
            destination = runtime / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, destination)

        # java_props_md.c exposes the WASTE runtime as Linux for Java
        # compatibility. Give MFontConfiguration a Linux-specific copy so it
        # selects this bundled map instead of probing native Fontconfig.
        generic_font_config = runtime / "lib/fontconfig.properties.src"
        if generic_font_config.is_file():
            shutil.copy2(generic_font_config, runtime / "lib/fontconfig.Linux.properties")

        runtime_launcher = runtime / "bin/java.wasm"
        runtime_launcher.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(launcher, runtime_launcher)
        command = temporary / "usr/bin/java"
        command.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(launcher, command)
        command.chmod(0o755)

        release_text = (runtime / "release").read_text() if (runtime / "release").is_file() else ""
        has_compiler = "jdk.compiler" in release_text
        if has_compiler:
            javac_source = REPO / "src/aux/java/javac"
            if not javac_source.is_file():
                raise ValueError(f"WASTE javac launcher wrapper is missing: {javac_source}")
            javac_command = temporary / "usr/bin/javac"
            shutil.copy2(javac_source, javac_command)
            javac_command.chmod(0o755)

        pins = json.loads((REPO / "src/aux/java/sources.json").read_text())
        profile = temporary / "usr/share/waste/java-profile.json"
        profile.parent.mkdir(parents=True, exist_ok=True)
        profile.write_text(json.dumps({
            "format": 1,
            "runtime": "OpenJDK Zero 21, wasm32-unknown-waste",
            "source_revision": pins["sources"]["jdk21u"]["revision"],
            "launcher": "/usr/bin/java",
            **({"javac": "/usr/bin/javac"} if has_compiler else {}),
            "java_home": "/usr/lib/jvm/waste-openjdk-21",
            "libc_profile": "shared-v1",
        }, indent=2) + "\n")

        if output.exists():
            shutil.rmtree(output)
        temporary.rename(output)
        print(f"Staged Java runtime package: {output}")
        print(f"Runtime files: {sum(1 for p in output.rglob('*') if p.is_file())}")
    finally:
        if temporary.exists():
            shutil.rmtree(temporary)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("--launcher", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        stage(args.image, args.launcher, args.output)
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, f"java package: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
