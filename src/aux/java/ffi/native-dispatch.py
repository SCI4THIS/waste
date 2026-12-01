#!/usr/bin/env python3
"""Generate exact Wasm call_indirect signatures from the boot JDK classes."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess


def u1(data: bytes, offset: int) -> tuple[int, int]:
    return data[offset], offset + 1


def u2(data: bytes, offset: int) -> tuple[int, int]:
    return struct.unpack_from(">H", data, offset)[0], offset + 2


def u4(data: bytes, offset: int) -> tuple[int, int]:
    return struct.unpack_from(">I", data, offset)[0], offset + 4


def native_methods(path: Path) -> list[str]:
    data = path.read_bytes()
    if data[:4] != b"\xca\xfe\xba\xbe":
        return []
    offset = 8
    count, offset = u2(data, offset)
    constants: list[str | None] = [None] * count
    index = 1
    while index < count:
        tag, offset = u1(data, offset)
        if tag == 1:
            size, offset = u2(data, offset)
            constants[index] = data[offset:offset + size].decode("utf-8", "replace")
            offset += size
        elif tag in (3, 4):
            offset += 4
        elif tag in (5, 6):
            offset += 8
            index += 1
        elif tag in (7, 8, 16, 19, 20):
            offset += 2
        elif tag in (9, 10, 11, 12, 17, 18):
            offset += 4
        elif tag == 15:
            offset += 3
        else:
            raise ValueError(f"{path}: unknown constant-pool tag {tag}")
        index += 1

    offset += 6  # access flags, this class, super class
    interfaces, offset = u2(data, offset)
    offset += interfaces * 2
    fields, offset = u2(data, offset)
    for _ in range(fields):
        offset += 6
        attributes, offset = u2(data, offset)
        for _ in range(attributes):
            _, offset = u2(data, offset)
            size, offset = u4(data, offset)
            offset += size

    methods, offset = u2(data, offset)
    result = []
    for _ in range(methods):
        flags, offset = u2(data, offset)
        _, offset = u2(data, offset)
        descriptor_index, offset = u2(data, offset)
        attributes, offset = u2(data, offset)
        if flags & 0x0100:
            descriptor = constants[descriptor_index]
            if descriptor is None:
                raise ValueError(f"{path}: native method has no descriptor")
            result.append(descriptor)
        for _ in range(attributes):
            _, offset = u2(data, offset)
            size, offset = u4(data, offset)
            offset += size
    return result


def wasm_signature(descriptor: str) -> tuple[str, tuple[str, ...]]:
    if not descriptor.startswith("("):
        raise ValueError(f"invalid method descriptor: {descriptor}")
    offset = 1
    args = ["i32", "i32"]  # JNIEnv* and jobject/jclass

    def read_type(position: int) -> tuple[str, int]:
        kind = descriptor[position]
        while kind == "[":
            position += 1
            kind = descriptor[position]
        if kind == "L":
            end = descriptor.find(";", position)
            if end < 0:
                raise ValueError(f"invalid object type in {descriptor}")
            return "i32", end + 1
        types = {"B": "i32", "C": "i32", "S": "i32", "Z": "i32",
                 "I": "i32", "J": "i64", "F": "f32", "D": "f64"}
        if kind not in types:
            raise ValueError(f"unsupported native descriptor {descriptor}")
        return types[kind], position + 1

    while offset < len(descriptor) and descriptor[offset] != ")":
        value, offset = read_type(offset)
        args.append(value)
    if offset >= len(descriptor):
        raise ValueError(f"invalid method descriptor: {descriptor}")
    offset += 1
    result = "void" if descriptor[offset:] == "V" else read_type(offset)[0]
    return result, tuple(args)


def c_type(kind: str) -> str:
    return {"i32": "int32_t", "i64": "int64_t",
            "f32": "float", "f64": "double"}[kind]


def key(result: str, args: tuple[str, ...]) -> int:
    kinds = {"i32": 0, "i64": 1, "f32": 2, "f64": 3}
    value = (len(args) << 59) | ((0 if result == "void" else kinds[result] + 1) << 56)
    for index, kind in enumerate(args):
        value |= kinds[kind] << (2 * index)
    return value


def render(signatures: set[tuple[str, tuple[str, ...]]]) -> str:
    output = [
        "/* Generated from the matching boot JDK's native method descriptors. */",
        "#include <stdint.h>",
        "#include <string.h>",
        "_Static_assert(sizeof(void (*)(void)) == sizeof(uintptr_t), \"Wasm function pointer width\");",
        "_Static_assert(sizeof(void *) == 4, \"Wasm32 pointer width\");",
        "static int waste_ffi_direct_kind(const ffi_type *type) {",
        "    if (!type || type->elements) return -1;",
        "    switch (type->type) {",
        "    case FFI_TYPE_UINT8: case FFI_TYPE_SINT8: case FFI_TYPE_UINT16:",
        "    case FFI_TYPE_SINT16: case FFI_TYPE_INT: case FFI_TYPE_UINT32:",
        "    case FFI_TYPE_SINT32: case FFI_TYPE_POINTER: return 0;",
        "    case FFI_TYPE_UINT64: case FFI_TYPE_SINT64: return 1;",
        "    case FFI_TYPE_FLOAT: return 2;",
        "    case FFI_TYPE_DOUBLE: return 3;",
        "    default: return -1;",
        "    }",
        "}",
        "static int32_t waste_ffi_direct_i32(const ffi_type *type, const void *source) {",
        "    uint32_t bits = 0;",
        "    switch (type->type) {",
        "    case FFI_TYPE_UINT8: { uint8_t v; memcpy(&v, source, sizeof(v)); bits = v; break; }",
        "    case FFI_TYPE_SINT8: { int8_t v; memcpy(&v, source, sizeof(v)); bits = (uint32_t)(int32_t)v; break; }",
        "    case FFI_TYPE_UINT16: { uint16_t v; memcpy(&v, source, sizeof(v)); bits = v; break; }",
        "    case FFI_TYPE_SINT16: { int16_t v; memcpy(&v, source, sizeof(v)); bits = (uint32_t)(int32_t)v; break; }",
        "    case FFI_TYPE_INT: case FFI_TYPE_UINT32: case FFI_TYPE_SINT32:",
        "    case FFI_TYPE_POINTER: memcpy(&bits, source, sizeof(bits)); break;",
        "    default: __builtin_trap();",
        "    }",
        "    return (int32_t)bits;",
        "}",
        "static int64_t waste_ffi_direct_i64(const ffi_type *type, const void *source) {",
        "    int64_t value;",
        "    if (type->type != FFI_TYPE_UINT64 && type->type != FFI_TYPE_SINT64) __builtin_trap();",
        "    memcpy(&value, source, sizeof(value));",
        "    return value;",
        "}",
        "static float waste_ffi_direct_f32(const ffi_type *type, const void *source) {",
        "    float value; if (type->type != FFI_TYPE_FLOAT) __builtin_trap();",
        "    memcpy(&value, source, sizeof(value)); return value;",
        "}",
        "static double waste_ffi_direct_f64(const ffi_type *type, const void *source) {",
        "    double value; if (type->type != FFI_TYPE_DOUBLE) __builtin_trap();",
        "    memcpy(&value, source, sizeof(value)); return value;",
        "}",
        "static int waste_ffi_direct_dispatch(ffi_cif *cif, void (*function)(void),",
        "        void *result, void **values) {",
        "    if (!cif || cif->nargs > 28 || (cif->nargs && !values)) return 0;",
        "    uint64_t dispatch_key = (uint64_t)cif->nargs << 59;",
        "    int result_kind = cif->rtype && cif->rtype->type == FFI_TYPE_VOID ? -2 :",
        "        waste_ffi_direct_kind(cif ? cif->rtype : NULL);",
        "    if (result_kind == -2) dispatch_key |= 0;",
        "    else if (result_kind >= 0) dispatch_key |= (uint64_t)(result_kind + 1) << 56;",
        "    else return 0;",
        "    for (unsigned i = 0; i < cif->nargs; ++i) {",
        "        int kind = waste_ffi_direct_kind(cif->arg_types[i]);",
        "        if (kind < 0) return 0;",
        "        dispatch_key |= (uint64_t)kind << (2 * i);",
        "    }",
        "    switch (dispatch_key) {",
    ]
    for number, (result, args) in enumerate(sorted(signatures, key=lambda item: key(*item))):
        fn_name = f"waste_ffi_direct_fn_{number}"
        output.append(f"    case UINT64_C(0x{key(result, args):016x}): {{")
        params = ", ".join(c_type(arg) for arg in args) or "void"
        output.append(f"        typedef {c_type(result) if result != 'void' else 'void'} (*{fn_name})({params});")
        call_args = []
        for index, kind in enumerate(args):
            helper = {"i32": "i32", "i64": "i64", "f32": "f32", "f64": "f64"}[kind]
            output.append(f"        {c_type(kind)} a{index} = waste_ffi_direct_{helper}(cif->arg_types[{index}], values[{index}]);")
            call_args.append(f"a{index}")
        target = f"(({fn_name})(uintptr_t)function)"
        invocation = f"{target}({', '.join(call_args)})"
        if result == "void":
            output.append(f"        {invocation};")
        else:
            output.append(f"        {c_type(result)} returned = {invocation};")
            output.append(f"        if (result) memcpy(result, &returned, sizeof(returned));")
        output.extend(["        return 1;", "    }"])
    output.extend(["    default: return 0;", "    }", "}", ""])
    return "\n".join(output)


def write_changed(path: Path, content: str) -> None:
    if not path.is_file() or path.read_text() != content:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--modules", type=Path, required=True)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--boot-jdk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    version_conf = (args.source / "make/conf/version-numbers.conf").read_text()
    expected = tuple(int(re.search(rf"^DEFAULT_VERSION_{part}=(\d+)", version_conf, re.M)[1])
                     for part in ("FEATURE", "INTERIM", "UPDATE"))
    release = (args.boot_jdk / "release").read_text()
    observed_text = re.search(r'^JAVA_VERSION="([^"]+)"', release, re.M)[1]
    observed_match = re.match(r"(\d+)\.(\d+)\.(\d+)", observed_text)
    observed = tuple(int(value) for value in observed_match.groups()) if observed_match else ()
    if observed != expected:
        raise ValueError(f"direct FFI dispatch needs boot JDK {'.'.join(map(str, expected))}; "
                         f"observed {observed_text}")
    module_count = sum(1 for path in args.modules.iterdir() if path.is_dir())
    classes = list(args.modules.rglob("*.class"))
    descriptors = [descriptor for path in classes for descriptor in native_methods(path)]
    signatures = {wasm_signature(descriptor) for descriptor in descriptors}
    if module_count < 50 or len(signatures) < 100 or not signatures:
        raise ValueError(f"incomplete boot-module signature set: {module_count} modules, "
                         f"{len(signatures)} signatures")
    write_changed(args.output, render(signatures))
    print(f"Generated direct FFI dispatch: {len(signatures)} signatures from "
          f"{len(descriptors)} native declarations in {module_count} modules")


if __name__ == "__main__":
    main()
