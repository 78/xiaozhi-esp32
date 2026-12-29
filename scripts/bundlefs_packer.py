"""Pack and inspect generic SafeTensors-style Bundles and BundleFS v3 images.

Generic Bundle v1 layout (all integers little-endian):
  - 16-byte prefix: magic "BUNDLE\\0\\0" (8B), version=1 (u16), flags=0 (u16), header_size=N (u32)
  - N-byte UTF-8 JSON header, right-padded with ASCII spaces (0x20) so N % 16 == 0:
      {"meta": {...}, "entries": {"<name>": {"offset": ..., "size": ...}}}
  - Contiguous binary data region starting at 16 + N, each entry 16-byte aligned.

BundleFS v3 layout matches src/runtime/bundlefs/bundlefs.cpp and bundlefs_format.h.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import struct
import sys
import zlib
from dataclasses import dataclass
from typing import Any, Mapping

BUNDLE_MAGIC = b'BUNDLE\0\0'
BUNDLE_VERSION = 1
BUNDLE_PREFIX = struct.Struct('<8sHHI')
BUNDLE_ALIGNMENT = 16
BUNDLE_MAX_HEADER_SIZE = 16 * 1024

BUNDLEFS_MAGIC = b'MPBUNDLE'
BUNDLEFS_VERSION = 3
BUNDLEFS_BANK_COUNT = 4
BUNDLEFS_MIN_BANK_SIZE = 16 * 1024
BUNDLEFS_MIN_METADATA_SIZE = BUNDLEFS_BANK_COUNT * BUNDLEFS_MIN_BANK_SIZE
BUNDLEFS_DEFAULT_BLOCK_SIZE = 64 * 1024
BUNDLEFS_DEFAULT_ERASE_SIZE = 4 * 1024
BUNDLEFS_DEFAULT_CAPACITY = 50
BUNDLEFS_COMMIT_MARKER = 0x434F4D54
BUNDLEFS_HEADER = struct.Struct('<8sHHIQHHIIIQIIHHI')
BUNDLEFS_ENTRY = struct.Struct('<65s3xIIII32sI')
_VALID_STORE_NAME = re.compile(r'^[A-Za-z0-9_.-]{1,64}$')


def _round_up(value: int, alignment: int) -> int:
    return ((value + alignment - 1) // alignment) * alignment


def pack_bundle(
    entries: Mapping[str, bytes] | list[tuple[str, bytes]],
    meta: dict[str, Any] | None = None,
    entry_extras: Mapping[str, dict[str, Any]] | None = None,
) -> bytes:
    """Pack named binary entries and optional metadata into a Generic Bundle v1."""
    items = list(entries.items()) if isinstance(entries, Mapping) else list(entries)
    if meta is not None and not isinstance(meta, dict):
        raise ValueError('meta must be a JSON object (dict) or None')

    payload = bytearray()
    entry_index: dict[str, dict[str, Any]] = {}
    for name, data in items:
        if not isinstance(name, str) or not name:
            raise ValueError('entry name must be a non-empty string')
        if name in entry_index:
            raise ValueError(f'duplicate entry name: {name}')
        if not isinstance(data, (bytes, bytearray, memoryview)):
            raise TypeError(f'entry {name!r} payload must be bytes-like')
        raw = bytes(data)
        offset = _round_up(len(payload), BUNDLE_ALIGNMENT)
        if offset > len(payload):
            payload.extend(b'\x00' * (offset - len(payload)))
        payload.extend(raw)
        record: dict[str, Any] = {'offset': offset, 'size': len(raw)}
        if entry_extras and name in entry_extras:
            for k, v in entry_extras[name].items():
                if k in ('offset', 'size'):
                    raise ValueError(f'entry_extras[{name!r}] cannot override {k!r}')
                record[k] = v
        entry_index[name] = record

    header_obj: dict[str, Any] = {}
    if meta is not None:
        header_obj['meta'] = meta
    header_obj['entries'] = entry_index

    json_bytes = json.dumps(header_obj, ensure_ascii=False, separators=(',', ':')).encode('utf-8')
    padded_size = _round_up(len(json_bytes), BUNDLE_ALIGNMENT)
    if padded_size == 0 or padded_size > BUNDLE_MAX_HEADER_SIZE:
        raise ValueError(f'Bundle JSON header size {padded_size} exceeds limit {BUNDLE_MAX_HEADER_SIZE}')
    padded_json = json_bytes + b' ' * (padded_size - len(json_bytes))

    prefix = BUNDLE_PREFIX.pack(BUNDLE_MAGIC, BUNDLE_VERSION, 0, padded_size)
    return prefix + padded_json + bytes(payload)


def read_bundle(data: bytes | bytearray | memoryview) -> tuple[dict[str, Any] | None, dict[str, bytes]]:
    """Validate and unpack a Generic Bundle v1 into (meta, {name: bytes})."""
    buf = memoryview(data)
    if len(buf) < BUNDLE_PREFIX.size:
        raise ValueError('data shorter than 16-byte Bundle prefix')
    magic, version, flags, header_size = BUNDLE_PREFIX.unpack_from(buf, 0)
    if magic != BUNDLE_MAGIC:
        raise ValueError(f'invalid Bundle magic: {magic!r}')
    if version != BUNDLE_VERSION:
        raise ValueError(f'unsupported Bundle version: {version}')
    if flags != 0:
        raise ValueError(f'non-zero Bundle flags: {flags}')
    if header_size == 0 or header_size > BUNDLE_MAX_HEADER_SIZE or header_size % BUNDLE_ALIGNMENT != 0:
        raise ValueError(f'invalid Bundle header_size: {header_size}')
    if BUNDLE_PREFIX.size + header_size > len(buf):
        raise ValueError('Bundle header extends past end of file')

    raw_json = bytes(buf[BUNDLE_PREFIX.size:BUNDLE_PREFIX.size + header_size])
    stripped = raw_json.rstrip(b' ')
    header_obj = json.loads(stripped.decode('utf-8'))
    if not isinstance(header_obj, dict):
        raise ValueError('Bundle JSON header must be an object')

    meta = header_obj.get('meta')
    if meta is not None and not isinstance(meta, dict):
        raise ValueError('Bundle meta must be an object')

    entries_obj = header_obj.get('entries', {})
    if not isinstance(entries_obj, dict):
        raise ValueError('Bundle entries must be an object')

    payload_base = BUNDLE_PREFIX.size + header_size
    payload_size = len(buf) - payload_base
    entries: dict[str, bytes] = {}
    for name, info in entries_obj.items():
        if not name or not isinstance(info, dict):
            raise ValueError(f'invalid entry descriptor for {name!r}')
        offset = info.get('offset')
        size = info.get('size')
        if (not isinstance(offset, int) or isinstance(offset, bool) or
                not isinstance(size, int) or isinstance(size, bool)):
            raise ValueError(f'entry {name!r} offset/size must be integers')
        if offset < 0 or size < 0 or offset % BUNDLE_ALIGNMENT != 0 or offset + size > payload_size:
            raise ValueError(f'entry {name!r} out of bounds or misaligned')
        entries[name] = bytes(buf[payload_base + offset:payload_base + offset + size])

    return meta, entries


@dataclass(frozen=True)
class BundleFsGeometry:
    partition_size: int
    data_block_size: int
    bank_size: int
    data_offset: int
    data_block_count: int
    entry_capacity: int
    record_size: int


def plan_geometry(
    partition_size: int,
    block_size: int = BUNDLEFS_DEFAULT_BLOCK_SIZE,
    entry_capacity: int = BUNDLEFS_DEFAULT_CAPACITY,
    erase_size: int = BUNDLEFS_DEFAULT_ERASE_SIZE,
) -> BundleFsGeometry:
    """Replicate BundleFs::PlanGeometry() from src/runtime/bundlefs/bundlefs.cpp."""
    if partition_size <= 0 or block_size <= 0 or (block_size & (block_size - 1)) != 0:
        raise ValueError('partition_size and power-of-two block_size must be positive')
    if block_size % erase_size != 0:
        raise ValueError('block_size must be a multiple of erase_size')
    if not 1 <= entry_capacity <= 0xFFFF:
        raise ValueError('entry_capacity must be in 1..65535')

    data_offset = _round_up(max(BUNDLEFS_MIN_METADATA_SIZE, block_size), block_size)
    for _ in range(8):
        if data_offset >= partition_size:
            raise ValueError(f'partition_size {partition_size} too small for metadata')
        data_blocks = (partition_size - data_offset) // block_size
        if data_blocks <= 0:
            raise ValueError(f'partition_size {partition_size} leaves zero data blocks')
        record_size = BUNDLEFS_HEADER.size + entry_capacity * BUNDLEFS_ENTRY.size + data_blocks * 4 + 8
        bank_size = _round_up(max(record_size, BUNDLEFS_MIN_BANK_SIZE), erase_size)
        required_offset = _round_up(bank_size * BUNDLEFS_BANK_COUNT, block_size)
        if required_offset <= data_offset:
            return BundleFsGeometry(
                partition_size=partition_size,
                data_block_size=block_size,
                bank_size=bank_size,
                data_offset=data_offset,
                data_block_count=data_blocks,
                entry_capacity=entry_capacity,
                record_size=record_size,
            )
        data_offset = required_offset
    raise ValueError('failed to converge BundleFS geometry')


def make_bundlefs_image(
    files: Mapping[str, bytes],
    partition_size: int,
    *,
    block_size: int = BUNDLEFS_DEFAULT_BLOCK_SIZE,
    entry_capacity: int = BUNDLEFS_DEFAULT_CAPACITY,
    erase_size: int = BUNDLEFS_DEFAULT_ERASE_SIZE,
    trimmed: bool = True,
) -> bytes:
    """Build a BundleFS v3 partition image (trimmed to last used block by default)."""
    geom = plan_geometry(partition_size, block_size=block_size, entry_capacity=entry_capacity, erase_size=erase_size)
    if len(files) > geom.entry_capacity:
        raise ValueError(f'file count {len(files)} exceeds entry_capacity {geom.entry_capacity}')

    record = bytearray(geom.record_size)
    used_blocks = 0
    block_payloads: list[tuple[int, bytes]] = []

    for index, (name, data) in enumerate(files.items()):
        if not _VALID_STORE_NAME.fullmatch(name):
            raise ValueError(f'invalid BundleFS filename: {name!r}')
        if not data:
            raise ValueError(f'BundleFS file {name!r} must be non-empty')
        count = (len(data) + geom.data_block_size - 1) // geom.data_block_size
        if used_blocks + count > geom.data_block_count:
            raise ValueError(
                f'files require {used_blocks + count} blocks ({(used_blocks + count) * geom.data_block_size} B), '
                f'partition holds {geom.data_block_count} blocks ({geom.data_block_count * geom.data_block_size} B)'
            )
        digest = hashlib.sha256(data).digest()
        content_id = int.from_bytes(digest[:4], 'big')
        BUNDLEFS_ENTRY.pack_into(
            record,
            BUNDLEFS_HEADER.size + index * BUNDLEFS_ENTRY.size,
            name.encode('ascii'),
            len(data),
            content_id,
            used_blocks,
            count,
            digest,
            0,
        )
        block_map_base = BUNDLEFS_HEADER.size + geom.entry_capacity * BUNDLEFS_ENTRY.size
        for j in range(count):
            struct.pack_into('<I', record, block_map_base + (used_blocks + j) * 4, used_blocks + j)
        block_payloads.append((geom.data_offset + used_blocks * geom.data_block_size, data))
        used_blocks += count

    allocation_cursor = used_blocks % geom.data_block_count
    BUNDLEFS_HEADER.pack_into(
        record,
        0,
        BUNDLEFS_MAGIC,
        BUNDLEFS_VERSION,
        BUNDLEFS_HEADER.size,
        geom.record_size,
        1,  # generation
        0,  # bank_index
        BUNDLEFS_BANK_COUNT,
        geom.bank_size,
        geom.data_offset,
        geom.data_block_size,
        geom.partition_size,
        geom.data_block_count,
        allocation_cursor,
        len(files),
        geom.entry_capacity,
        used_blocks,
    )
    # CRC covers record body + zero checksum word + erased commit marker.
    struct.pack_into('<II', record, geom.record_size - 8, 0, 0xFFFFFFFF)
    checksum = zlib.crc32(record) & 0xFFFFFFFF
    struct.pack_into('<II', record, geom.record_size - 8, checksum, BUNDLEFS_COMMIT_MARKER)

    output_size = (geom.data_offset + used_blocks * geom.data_block_size) if trimmed else geom.partition_size
    image = bytearray(b'\xff' * output_size)
    image[:geom.record_size] = record
    for start, data in block_payloads:
        image[start:start + len(data)] = data
    return bytes(image)


def read_bundlefs_image(data: bytes | bytearray | memoryview) -> tuple[BundleFsGeometry, dict[str, bytes]]:
    """Verify and extract all files from a BundleFS v3 image (full or trimmed)."""
    buf = memoryview(data)
    if len(buf) < BUNDLEFS_HEADER.size:
        raise ValueError('image shorter than 64-byte BundleFS header')
    (
        magic,
        version,
        header_size,
        record_size,
        generation,
        bank_index,
        bank_count,
        bank_size,
        data_offset,
        block_size,
        partition_size,
        data_blocks,
        cursor,
        file_count,
        entry_capacity,
        used_blocks,
    ) = BUNDLEFS_HEADER.unpack_from(buf, 0)

    if magic != BUNDLEFS_MAGIC or version != BUNDLEFS_VERSION or header_size != BUNDLEFS_HEADER.size:
        raise ValueError('not a valid BundleFS v3 record at bank 0')
    expected_record = BUNDLEFS_HEADER.size + entry_capacity * BUNDLEFS_ENTRY.size + data_blocks * 4 + 8
    if record_size != expected_record or bank_count != BUNDLEFS_BANK_COUNT or bank_index >= bank_count:
        raise ValueError('inconsistent BundleFS v3 geometry')
    if generation == 0 or file_count > entry_capacity or used_blocks > data_blocks or cursor >= data_blocks:
        raise ValueError('invalid BundleFS v3 catalog counts')
    if len(buf) < record_size:
        raise ValueError('image truncated inside catalog record')

    checksum, marker = struct.unpack_from('<II', buf, record_size - 8)
    if marker != BUNDLEFS_COMMIT_MARKER:
        raise ValueError('BundleFS catalog is not committed')
    expected_crc = zlib.crc32(bytes(buf[:record_size - 8]) + b'\x00' * 4 + b'\xff' * 4) & 0xFFFFFFFF
    if checksum != expected_crc:
        raise ValueError(f'BundleFS checksum mismatch: got 0x{checksum:08x}, expected 0x{expected_crc:08x}')

    geom = BundleFsGeometry(
        partition_size=partition_size,
        data_block_size=block_size,
        bank_size=bank_size,
        data_offset=data_offset,
        data_block_count=data_blocks,
        entry_capacity=entry_capacity,
        record_size=record_size,
    )
    files: dict[str, bytes] = {}
    seen_blocks: set[int] = set()
    block_map_base = BUNDLEFS_HEADER.size + entry_capacity * BUNDLEFS_ENTRY.size
    for i in range(file_count):
        raw_name, size, content_id, map_off, block_count, sha, reserved = BUNDLEFS_ENTRY.unpack_from(
            buf, BUNDLEFS_HEADER.size + i * BUNDLEFS_ENTRY.size
        )
        name = raw_name.split(b'\0', 1)[0].decode('ascii')
        if not name or name in files or reserved != 0 or size == 0:
            raise ValueError(f'invalid catalog entry {i}')
        if block_count != (size + block_size - 1) // block_size or map_off + block_count > used_blocks:
            raise ValueError(f'invalid block count for {name!r}')
        body = bytearray()
        for j in range(block_count):
            (block,) = struct.unpack_from('<I', buf, block_map_base + (map_off + j) * 4)
            if block >= data_blocks or block in seen_blocks:
                raise ValueError(f'duplicate or out-of-range block {block} in {name!r}')
            seen_blocks.add(block)
            start = data_offset + block * block_size
            end = start + block_size
            if end > len(buf):
                raise ValueError(f'image truncated at block {block} of {name!r}')
            body.extend(buf[start:end])
        file_bytes = bytes(body[:size])
        if hashlib.sha256(file_bytes).digest() != sha:
            raise ValueError(f'SHA-256 mismatch for {name!r}')
        if content_id != int.from_bytes(sha[:4], 'big'):
            raise ValueError(f'content_id mismatch for {name!r}')
        files[name] = file_bytes
    return geom, files


def _cli(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description='Pack and inspect Generic Bundles and BundleFS v3 images')
    sub = parser.add_subparsers(dest='cmd', required=True)

    p_pack = sub.add_parser('pack-bundle', help='Create a .bundle file from named entries and optional meta JSON')
    p_pack.add_argument('--meta', help='JSON string or @path/to/meta.json')
    p_pack.add_argument('--entry', action='append', default=[], metavar='NAME=PATH', help='Add entry from file')
    p_pack.add_argument('-o', '--output', required=True, help='Output .bundle path')

    p_insp = sub.add_parser('inspect-bundle', help='Inspect a .bundle file')
    p_insp.add_argument('path', help='Input .bundle path')

    p_img = sub.add_parser('make-image', help='Create a BundleFS v3 partition image')
    p_img.add_argument('--partition-size', required=True, type=lambda s: int(s, 0), help='Partition size in bytes')
    p_img.add_argument('--block-size', type=lambda s: int(s, 0), default=BUNDLEFS_DEFAULT_BLOCK_SIZE)
    p_img.add_argument('--entry-capacity', type=int, default=BUNDLEFS_DEFAULT_CAPACITY)
    p_img.add_argument('--full', action='store_true', help='Write full partition size instead of trimming trailing 0xFF')
    p_img.add_argument('--file', action='append', default=[], metavar='NAME=PATH', help='Add BundleFS file')
    p_img.add_argument('-o', '--output', required=True, help='Output image path')

    p_iimg = sub.add_parser('inspect-image', help='Inspect a BundleFS v3 partition image')
    p_iimg.add_argument('path', help='Input BundleFS image path')

    args = parser.parse_args(argv)
    if args.cmd == 'pack-bundle':
        meta = None
        if args.meta:
            if args.meta.startswith('@'):
                with open(args.meta[1:], 'r', encoding='utf-8') as f:
                    meta = json.load(f)
            else:
                meta = json.loads(args.meta)
        entries: list[tuple[str, bytes]] = []
        for spec in args.entry:
            name, path = spec.split('=', 1)
            with open(path, 'rb') as f:
                entries.append((name, f.read()))
        blob = pack_bundle(entries, meta=meta)
        os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
        with open(args.output, 'wb') as f:
            f.write(blob)
        print(f'Wrote {args.output} ({len(blob)} bytes, {len(entries)} entries)')
        return 0

    if args.cmd == 'inspect-bundle':
        with open(args.path, 'rb') as f:
            raw = f.read()
        meta, entries = read_bundle(raw)
        print(json.dumps({
            'size': len(raw),
            'meta': meta,
            'entries': {k: len(v) for k, v in entries.items()},
        }, ensure_ascii=False, indent=2))
        return 0

    if args.cmd == 'make-image':
        files: dict[str, bytes] = {}
        for spec in args.file:
            name, path = spec.split('=', 1)
            with open(path, 'rb') as f:
                files[name] = f.read()
        img = make_bundlefs_image(
            files,
            args.partition_size,
            block_size=args.block_size,
            entry_capacity=args.entry_capacity,
            trimmed=not args.full,
        )
        os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
        with open(args.output, 'wb') as f:
            f.write(img)
        print(f'Wrote {args.output} ({len(img)} bytes, {len(files)} files)')
        return 0

    if args.cmd == 'inspect-image':
        with open(args.path, 'rb') as f:
            raw = f.read()
        geom, files = read_bundlefs_image(raw)
        print(json.dumps({
            'partition_size': geom.partition_size,
            'data_block_size': geom.data_block_size,
            'data_block_count': geom.data_block_count,
            'entry_capacity': geom.entry_capacity,
            'record_size': geom.record_size,
            'files': {k: len(v) for k, v in files.items()},
        }, ensure_ascii=False, indent=2))
        return 0

    return 1


if __name__ == '__main__':
    sys.exit(_cli())
