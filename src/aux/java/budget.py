#!/usr/bin/env python3
"""Measure and enforce the Java runtime and standalone page size budgets."""
from __future__ import annotations

import argparse
import gzip
import json
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
LIMITS = {
    "full": {"runtime_package_bytes": 165_000_000,
             "page_bytes": 104_857_600, "page_gzip_bytes": 104_857_600},
    "plantuml": {"runtime_package_bytes": 90_000_000,
                 "page_bytes": 104_857_600, "page_gzip_bytes": 104_857_600},
}


def output_path(path: Path) -> Path:
    path = path.resolve()
    build = (REPO / "build").resolve()
    if not path.is_relative_to(build) or path == build:
        raise ValueError("Java budget reports must be under repository build/")
    return path


def regular_bytes(root: Path) -> int:
    if not root.is_dir():
        raise ValueError(f"runtime package directory is missing: {root}")
    return sum(path.stat().st_size for path in root.rglob("*")
               if path.is_file() and not path.is_symlink())


class ByteCounter:
    def __init__(self) -> None:
        self.size = 0

    def write(self, data: bytes) -> int:
        self.size += len(data)
        return len(data)


def gzip_bytes(path: Path) -> int:
    if not path.is_file():
        raise ValueError(f"standalone HTML page is missing: {path}")
    counter = ByteCounter()
    with path.open("rb") as source, gzip.GzipFile(
            filename="", mode="wb", fileobj=counter,
            compresslevel=6, mtime=0) as compressed:
        while chunk := source.read(1024 * 1024):
            compressed.write(chunk)
    return counter.size


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", required=True, choices=sorted(LIMITS))
    parser.add_argument("--runtime-package", required=True, type=Path)
    parser.add_argument("--page", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        package = args.runtime_package.resolve(strict=True)
        page = args.page.resolve(strict=True)
        report_path = output_path(args.output)
        sizes = {"runtime_package_bytes": regular_bytes(package),
                 "page_bytes": page.stat().st_size,
                 "page_gzip_bytes": gzip_bytes(page)}
        limits = LIMITS[args.profile]
        over = {name: {"actual": sizes[name], "limit": limits[name]}
                for name in limits if sizes[name] > limits[name]}
        report = {"format": 1, "profile": args.profile,
                  "runtime_package": str(package), "page": str(page),
                  "sizes": sizes, "limits": limits, "over_budget": over,
                  "passed": not over}
        report_path.parent.mkdir(parents=True, exist_ok=True)
        report_path.write_text(json.dumps(report, indent=2) + "\n")
        print(f"Java {args.profile} size budget: "
              f"package {sizes['runtime_package_bytes']} / "
              f"{limits['runtime_package_bytes']}; page "
              f"{sizes['page_bytes']} / {limits['page_bytes']}; gzip "
              f"{sizes['page_gzip_bytes']} / {limits['page_gzip_bytes']}")
        if over:
            for name, values in over.items():
                print(f"Over budget: {name}: {values['actual']} > {values['limit']}")
            return 1
        print(f"Java size report: {report_path}")
        return 0
    except (OSError, ValueError) as error:
        parser.exit(1, f"Java size budget: {error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
