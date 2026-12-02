#!/usr/bin/env python3
"""Stage-time uncompression for pre-compressed archives in VFS tar packaging.

Rewrites temporary staging copies of pre-deflated JAR/jimage containers to
uncompressed payloads so whole-archive LZMA2 (xz) deduplicates across entries
while checked-in src/vfs remains under Git's 100 MiB file limit.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import struct
import zipfile
import zlib
from pathlib import Path

JIMAGE_MAGIC = 0xCAFEDADA
JIMAGE_VERSION = 0x10000
RESOURCE_HEADER_MAGIC = 0xCAFEFAFA

ATTR_END = 0
ATTR_MODULE = 1
ATTR_PARENT = 2
ATTR_BASE = 3
ATTR_EXTENSION = 4
ATTR_OFFSET = 5
ATTR_COMPRESSED = 6
ATTR_UNCOMPRESSED = 7

JIMAGE_RELPATH = "usr/lib/jvm/waste-openjdk-21/lib/modules"
PLANTUML_RELPATH = "usr/share/plantuml/plantuml.jar"
CTSYM_RELPATH = "usr/lib/jvm/waste-openjdk-21/lib/ct.sym"
ZIP_STORED_RELPATHS = (PLANTUML_RELPATH, CTSYM_RELPATH)
TRANSFORMED_RELPATHS = (PLANTUML_RELPATH, CTSYM_RELPATH, JIMAGE_RELPATH)


def _preserve_stat(src_stat: os.stat_result, dst: Path) -> None:
    os.chmod(dst, src_stat.st_mode & 0o7777)
    os.utime(dst, ns=(src_stat.st_atime_ns, src_stat.st_mtime_ns))


def uncompress_jar(path: Path) -> bool:
    """Rewrite a ZIP/JAR file with ZIP_STORED entries. Returns True if changed."""
    with zipfile.ZipFile(path, "r") as zin:
        infos = zin.infolist()
        if all(info.compress_type == zipfile.ZIP_STORED for info in infos):
            return False

        src_stat = path.stat()
        tmp_path = path.with_name(f".{path.name}.stored.tmp")
        try:
            with zipfile.ZipFile(
                tmp_path, "w", compression=zipfile.ZIP_STORED, allowZip64=True
            ) as zout:
                for info in infos:
                    data = zin.read(info.filename)
                    out_info = zipfile.ZipInfo(info.filename, date_time=info.date_time)
                    out_info.compress_type = zipfile.ZIP_STORED
                    out_info.comment = info.comment
                    out_info.extra = info.extra
                    out_info.create_system = info.create_system
                    out_info.create_version = info.create_version
                    out_info.extract_version = max(20, info.extract_version)
                    out_info.flag_bits = info.flag_bits & ~0x0008
                    out_info.internal_attr = info.internal_attr
                    out_info.external_attr = info.external_attr
                    zout.writestr(out_info, data, compress_type=zipfile.ZIP_STORED)
            os.replace(tmp_path, path)
            _preserve_stat(src_stat, path)
            return True
        except Exception:
            if tmp_path.exists():
                tmp_path.unlink()
            raise


def _decode_jimage_attrs(loc_bytes: memoryview, offset: int) -> dict[int, int]:
    attrs: dict[int, int] = {}
    pos = offset
    while pos < len(loc_bytes):
        header = loc_bytes[pos]
        pos += 1
        kind = header >> 3
        if kind == ATTR_END:
            return attrs
        if kind >= 8:
            raise ValueError(f"invalid jimage attribute kind: {kind}")
        length = (header & 0x7) + 1
        if pos + length > len(loc_bytes):
            raise ValueError("truncated jimage location attributes")
        attrs[kind] = int.from_bytes(loc_bytes[pos:pos + length], "big")
        pos += length
    raise ValueError("unterminated jimage location attribute stream")


def _encode_jimage_attrs(attrs: dict[int, int]) -> bytes:
    out = bytearray()
    for kind in (ATTR_MODULE, ATTR_PARENT, ATTR_BASE, ATTR_EXTENSION,
                 ATTR_OFFSET, ATTR_COMPRESSED, ATTR_UNCOMPRESSED):
        val = attrs.get(kind, 0)
        if val == 0:
            continue
        n = max(1, (val.bit_length() + 7) // 8)
        if n > 8:
            raise ValueError(f"jimage attribute {kind} exceeds 64 bits: {val}")
        out.append((kind << 3) | (n - 1))
        out.extend(val.to_bytes(n, "big"))
    out.append(ATTR_END)
    return bytes(out)


def _parse_jimage(data: bytes):
    if len(data) < 28:
        raise ValueError("jimage file too small")
    magic, version, flags, res_count, tbl_len, loc_sz, str_sz = struct.unpack_from("<7I", data, 0)
    if magic != JIMAGE_MAGIC:
        raise ValueError(f"unexpected jimage magic: {hex(magic)}")
    if version != JIMAGE_VERSION:
        raise ValueError(f"unexpected jimage version: {hex(version)}")
    redirect_off = 28
    offsets_off = redirect_off + tbl_len * 4
    loc_off = offsets_off + tbl_len * 4
    str_off = loc_off + loc_sz
    data_off = str_off + str_sz
    if data_off > len(data):
        raise ValueError("truncated jimage index")
    view = memoryview(data)
    redirect_bytes = view[redirect_off:offsets_off]
    offsets = list(struct.unpack_from(f"<{tbl_len}I", view, offsets_off))
    loc_bytes = view[loc_off:str_off]
    str_bytes = view[str_off:data_off]
    res_data = view[data_off:]
    return (flags, res_count, tbl_len, redirect_bytes, offsets, loc_bytes, str_bytes, res_data)


def _jimage_str(str_bytes: memoryview, offset: int) -> str:
    raw = bytes(str_bytes)
    end = raw.index(0, offset)
    return raw[offset:end].decode("utf-8")


def _extract_jimage_resource(attrs: dict[int, int], res_data: memoryview,
                             str_bytes: memoryview) -> bytes:
    off = attrs.get(ATTR_OFFSET, 0)
    csize = attrs.get(ATTR_COMPRESSED, 0)
    usize = attrs.get(ATTR_UNCOMPRESSED, 0)
    if csize == 0:
        if off + usize > len(res_data):
            raise ValueError("truncated uncompressed jimage resource")
        return bytes(res_data[off:off + usize])
    if off + csize > len(res_data):
        raise ValueError("truncated compressed jimage resource")
    blob = res_data[off:off + csize]
    pos = 0
    while pos + 29 <= len(blob):
        rmagic, rsize, runc, name_off, _cfg_off, is_term = struct.unpack_from("<IQQIIB", blob, pos)
        if rmagic != RESOURCE_HEADER_MAGIC:
            break
        name = _jimage_str(str_bytes, name_off)
        if name != "zip" or is_term != 1:
            raise ValueError(f"unsupported jimage decompressor {name!r} (terminal={is_term})")
        pos += 29
        if pos + rsize > len(blob):
            raise ValueError("truncated compressed jimage payload")
        raw = zlib.decompress(bytes(blob[pos:pos + rsize]))
        if len(raw) != runc or len(raw) != usize:
            raise ValueError("decompressed jimage resource size mismatch")
        return raw
    raise ValueError("compressed jimage entry missing ResourceHeader")


def _jimage_entry_parts(str_bytes: memoryview, attrs: dict[int, int]) -> tuple[str, str]:
    mod = _jimage_str(str_bytes, attrs[ATTR_MODULE]) if ATTR_MODULE in attrs else ""
    parent = _jimage_str(str_bytes, attrs[ATTR_PARENT]) if ATTR_PARENT in attrs else ""
    base = _jimage_str(str_bytes, attrs[ATTR_BASE]) if ATTR_BASE in attrs else ""
    ext = _jimage_str(str_bytes, attrs[ATTR_EXTENSION]) if ATTR_EXTENSION in attrs else ""
    full = f"/{mod}/{parent}/{base}.{ext}" if ext else f"/{mod}/{parent}/{base}"
    while "//" in full:
        full = full.replace("//", "/")
    return mod, full


def _is_jimage_dir_offset_blob(mod: str, full: str) -> bool:
    return mod == "modules" or full in ("/modules", "/packages")


def uncompress_jimage(path: Path) -> bool:
    """Rewrite a --compress=2 jimage file without compression. Returns True if changed."""
    data = path.read_bytes()
    flags, res_count, tbl_len, redirect_bytes, offsets, loc_bytes, str_bytes, res_data = _parse_jimage(data)

    unique_locs = []
    seen_locs: dict[int, dict[int, int]] = {}
    has_compressed = False
    for off in offsets:
        if off == 0 or off in seen_locs:
            continue
        attrs = _decode_jimage_attrs(loc_bytes, off)
        seen_locs[off] = attrs
        unique_locs.append((off, attrs))
        if attrs.get(ATTR_COMPRESSED, 0) != 0:
            has_compressed = True

    if not has_compressed:
        return False

    new_res_data = bytearray()
    blob_offsets: dict[tuple[int, int, int], tuple[int, int]] = {}
    new_locs = bytearray(b"\x00")
    new_loc_map: dict[int, int] = {0: 0}

    # Emit resource blobs in original resource offset order to keep locality.
    ordered_locs = sorted(unique_locs, key=lambda item: (item[1].get(ATTR_OFFSET, 0), item[0]))
    for orig_loc_off, attrs in ordered_locs:
        key = (attrs.get(ATTR_OFFSET, 0), attrs.get(ATTR_COMPRESSED, 0), attrs.get(ATTR_UNCOMPRESSED, 0))
        if key not in blob_offsets:
            blob = _extract_jimage_resource(attrs, res_data, str_bytes)
            blob_offsets[key] = (len(new_res_data), len(blob))
            new_res_data.extend(blob)

    for orig_loc_off, attrs in unique_locs:
        key = (attrs.get(ATTR_OFFSET, 0), attrs.get(ATTR_COMPRESSED, 0), attrs.get(ATTR_UNCOMPRESSED, 0))
        new_attrs = dict(attrs)
        new_attrs[ATTR_OFFSET] = blob_offsets[key][0]
        new_attrs.pop(ATTR_COMPRESSED, None)
        new_loc_map[orig_loc_off] = len(new_locs)
        new_locs.extend(_encode_jimage_attrs(new_attrs))

    # Directory blobs under /modules and /packages store uint32 byte offsets into
    # the locations table. Remap them now that new_loc_map is complete; offset
    # counts and byte lengths are unchanged so blob_offsets/new_locs stay valid.
    remapped_blobs: set[int] = set()
    for orig_loc_off, attrs in unique_locs:
        mod, full = _jimage_entry_parts(str_bytes, attrs)
        if not _is_jimage_dir_offset_blob(mod, full):
            continue
        key = (attrs.get(ATTR_OFFSET, 0), attrs.get(ATTR_COMPRESSED, 0), attrs.get(ATTR_UNCOMPRESSED, 0))
        blob_off, blob_len = blob_offsets[key]
        if blob_len == 0 or blob_off in remapped_blobs:
            continue
        if blob_len % 4 != 0:
            raise ValueError(f"invalid jimage directory offset table length {blob_len} for {full}")
        remapped_blobs.add(blob_off)
        orig_child_offs = struct.unpack_from(f"<{blob_len // 4}I", new_res_data, blob_off)
        new_child_offs = []
        for child_off in orig_child_offs:
            mapped = new_loc_map.get(child_off)
            if mapped is None:
                raise ValueError(f"missing remapped jimage location offset {child_off} in {full}")
            new_child_offs.append(mapped)
        struct.pack_into(f"<{len(new_child_offs)}I", new_res_data, blob_off, *new_child_offs)

    new_offsets = [new_loc_map[off] for off in offsets]
    header = struct.pack(
        "<7I", JIMAGE_MAGIC, JIMAGE_VERSION, flags, res_count, tbl_len, len(new_locs), len(str_bytes)
    )
    src_stat = path.stat()
    tmp_path = path.with_name(f".{path.name}.uncompressed.tmp")
    try:
        with tmp_path.open("wb") as out:
            out.write(header)
            out.write(redirect_bytes)
            out.write(struct.pack(f"<{tbl_len}I", *new_offsets))
            out.write(new_locs)
            out.write(str_bytes)
            out.write(new_res_data)
        os.replace(tmp_path, path)
        _preserve_stat(src_stat, path)
        return True
    except Exception:
        if tmp_path.exists():
            tmp_path.unlink()
        raise


def iter_jimage_resources(data: bytes, include_loc_maps: bool = False):
    """Yield sorted (resource_path, uncompressed_bytes) pairs (plus optional loc map)."""
    _flags, _res_count, _tbl_len, _redirect, offsets, loc_bytes, str_bytes, res_data = _parse_jimage(data)
    entries = []
    loc_to_full: dict[int, str] = {}
    seen = set()
    for off in offsets:
        if off == 0 or off in seen:
            continue
        seen.add(off)
        attrs = _decode_jimage_attrs(loc_bytes, off)
        _mod, full = _jimage_entry_parts(str_bytes, attrs)
        loc_to_full[off] = full
        payload = _extract_jimage_resource(attrs, res_data, str_bytes)
        entries.append((full, payload))
    entries.sort(key=lambda item: item[0])
    if include_loc_maps:
        return entries, loc_to_full
    return entries


def verify_jar_equivalence(staged_bytes: bytes, source_bytes: bytes) -> None:
    import io
    with zipfile.ZipFile(io.BytesIO(staged_bytes), "r") as zs, \
            zipfile.ZipFile(io.BytesIO(source_bytes), "r") as zo:
        s_infos = zs.infolist()
        o_infos = zo.infolist()
        if [i.filename for i in s_infos] != [i.filename for i in o_infos]:
            raise ValueError("staged JAR entry list differs from source")
        for si, oi in zip(s_infos, o_infos):
            if zs.read(si.filename) != zo.read(oi.filename):
                raise ValueError(f"staged JAR entry content differs: {si.filename}")


def verify_jimage_equivalence(staged_bytes: bytes, source_bytes: bytes) -> None:
    s_header = struct.unpack_from("<7I", staged_bytes, 0)
    o_header = struct.unpack_from("<7I", source_bytes, 0)
    if s_header[:5] != o_header[:5] or s_header[6] != o_header[6]:
        raise ValueError("staged jimage header differs from source")
    s_entries, s_loc_to_full = iter_jimage_resources(staged_bytes, include_loc_maps=True)
    o_entries, o_loc_to_full = iter_jimage_resources(source_bytes, include_loc_maps=True)
    if len(s_entries) != len(o_entries):
        raise ValueError("staged jimage resource count differs from source")
    for (sp, sb), (op, ob) in zip(s_entries, o_entries):
        if sp != op:
            raise ValueError(f"staged jimage resource differs: {sp} vs {op}")
        if sp in ("/modules", "/packages") or sp.startswith("/modules/"):
            if len(sb) != len(ob) or len(sb) % 4 != 0:
                raise ValueError(f"staged jimage directory blob length differs for {sp}")
            s_offs = struct.unpack(f"<{len(sb) // 4}I", sb)
            o_offs = struct.unpack(f"<{len(ob) // 4}I", ob)
            s_names = [s_loc_to_full.get(off) for off in s_offs]
            o_names = [o_loc_to_full.get(off) for off in o_offs]
            if any(name is None for name in s_names) or s_names != o_names:
                raise ValueError(f"staged jimage directory entries differ for {sp}")
        elif hashlib.sha256(sb).digest() != hashlib.sha256(ob).digest():
            raise ValueError(f"staged jimage resource differs: {sp} vs {op}")


def update_staged_manifest(staging_dir: Path, changed: list[str]) -> None:
    """Update size and sha256 in staging vfs-manifest.json for uncompressed entries."""
    if not changed:
        return
    manifest_path = staging_dir / "vfs-manifest.json"
    if not manifest_path.is_file():
        return
    import json
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    changed_paths = {"/" + rel: staging_dir / rel for rel in changed}
    updated = set()
    total = 0
    for entry in manifest["entries"]:
        target = changed_paths.get(entry["path"])
        if target is not None:
            data = target.read_bytes()
            entry["size"] = len(data)
            entry["sha256"] = hashlib.sha256(data).hexdigest()
            updated.add(entry["path"])
        total += entry["size"]
    if updated != set(changed_paths):
        missing = sorted(set(changed_paths) - updated)
        raise ValueError(f"staged manifest missing uncompressed entries: {missing}")
    max_bytes = manifest.get("max_bytes")
    if isinstance(max_bytes, int) and total > max_bytes:
        raise ValueError(f"uncompressed VFS exceeds byte capacity: {total} > {max_bytes}")
    manifest_path.write_text(json.dumps(manifest, sort_keys=True) + "\n", encoding="utf-8")


def stage_uncompress(staging_dir: Path) -> list[str]:
    """Uncompress supported archives inside staging_dir. Returns modified relative paths."""
    changed = []
    for rel in ZIP_STORED_RELPATHS:
        zip_path = staging_dir / rel
        if zip_path.is_file() and uncompress_jar(zip_path):
            changed.append(rel)
    jimage_path = staging_dir / JIMAGE_RELPATH
    if jimage_path.is_file() and uncompress_jimage(jimage_path):
        changed.append(JIMAGE_RELPATH)
    update_staged_manifest(staging_dir, changed)
    return changed


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--staging", type=Path, required=True, help="Staging root directory")
    args = parser.parse_args()
    changed = stage_uncompress(args.staging)
    for rel in changed:
        size = (args.staging / rel).stat().st_size
        print(f"  Stage uncompressed: {rel} ({size:,} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
