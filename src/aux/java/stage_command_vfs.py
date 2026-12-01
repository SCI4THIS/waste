#!/usr/bin/env python3
"""Stage a build-only VFS with the compact Java image for command embedding."""
from __future__ import annotations

import argparse
from pathlib import Path
import shutil
import subprocess

REPO = Path(__file__).resolve().parents[3]


def under_build(path: Path) -> Path:
    path = path.resolve()
    build = (REPO / "build").resolve()
    if not path.is_relative_to(build) or path == build:
        raise ValueError("command VFS must be staged under repository build/")
    return path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runtime-package", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        output = under_build(args.output)
        runtime = args.runtime_package.resolve(strict=True)
        if not runtime.is_dir() or not (runtime / "usr/bin/java").is_file():
            raise ValueError("compact Java runtime package is incomplete")
        if output.exists():
            shutil.rmtree(output)
        def skip_submodule_aliases(directory: str, names: list[str]) -> set[str]:
            relative = Path(directory).relative_to(REPO / "src/vfs")
            if relative == Path("root/test/wasm-spec"):
                return {name for name in names if name in {"core", "custom"}}
            return set()

        shutil.copytree(REPO / "src/vfs", output, symlinks=True,
                        ignore=skip_submodule_aliases)
        subprocess.run([
            "python3", str(REPO / "src/html-rt/tools/vfs.py"), "install",
            "--root", str(output), "--component", "java", "--source", str(runtime),
        ], check=True)
        print(f"Staged compact Java command VFS: {output}")
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Java command VFS: {error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
