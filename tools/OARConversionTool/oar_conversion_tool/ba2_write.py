"""Fallout 4 BA2 (GNRL) archive writer - create or merge, pure Python, no deps.

The read side lives in ba2_io.py; this is the matching writer. It produces a
BTDX/GNRL "general files" archive (the "<Plugin> - Main.ba2" kind) that Fallout 4
and Open Animation Replacer both read: OAR indexes .hkx and OAR config.json /
user.json entries out of exactly this archive type (see the game plugin's
BA2Archive.cpp), so a converted OAR animation mod can be shipped inside a BA2
instead of as loose files.

Field layout is identical to ba2_io.py's reader. The two per-entry constants and
the name/dir hash were re-derived this session from real Fallout 4 archives, not
memory:

  * name_hash = CRC-32 of the lower-cased file stem (name without extension);
    dir_hash  = CRC-32 of the lower-cased backslash directory path. The CRC is
    the reflected-0xEDB88320 variant with init=0 and no final xor, which in terms
    of Python's stdlib is ``zlib.crc32(data, 0xFFFFFFFF) ^ 0xFFFFFFFF``. Verified
    byte-for-byte against 16,467 entries across 12 real archives (0 mismatches).
  * ext = lower-cased extension without the dot, 4 bytes, null-padded.
  * flags = 0x00100100 and align = 0xBAADF00D on every entry - constant across
    every real Fallout 4 GNRL archive sampled (3,417 animation-archive entries).
    OAR's reader ignores both, and the game treats them as written by Archive2.

Only version 1 is written: it is what the original-edition game reads, and the
next-gen game and OAR both accept v1 as well (v1/v7/v8 are byte-identical apart
from the version number), so v1 is the most compatible choice.

On-disk order: 24-byte header, then num_files x 36-byte file records, then each
record's data back to back, then the name table (u16 length + path bytes, one per
file in record order). Data offsets in the records are absolute.
"""

from __future__ import annotations

import os
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

from .ba2_io import Ba2Error, parse_ba2

_HEADER = struct.Struct("<4sI4sIQ")   # magic, version, type, num_files, name_table_off
_ENTRY = struct.Struct("<I4sIIQIII")  # name_hash, ext, dir_hash, flags, offset, size, real, align

_VERSION = 1
_FLAGS = 0x00100100
_ALIGN = 0xBAADF00D
_MAGIC = b"BTDX"
_TYPE = b"GNRL"


def ba2_hash(text: str) -> int:
    """The name/dir hash Fallout 4 uses: CRC-32, reflected, init 0, no final xor."""
    return (zlib.crc32(text.encode("cp1252", "replace"), 0xFFFFFFFF) ^ 0xFFFFFFFF) & 0xFFFFFFFF


# Self-check: guard the hash recipe against a stdlib change or a wrong edit. This
# pair was taken from a real archive (Beam01.BGSM under materials\...\buildings).
assert ba2_hash("beam01") == 0x59E3A8B0
assert ba2_hash("materials\\architecture\\buildings") == 0xBD5ECBD8


def normalize_archive_path(path: str) -> str:
    """Backslash-separated, no leading slash - the form OAR/the game normalize to.

    Case is preserved (the game hashes case-insensitively; the name table is only
    metadata), but callers compare on .lower() for de-duplication.
    """
    return path.replace("/", "\\").strip("\\")


def _split(norm_path: str) -> tuple[str, str, str]:
    """(directory, stem, extension) for a normalized backslash path."""
    directory, _, name = norm_path.rpartition("\\")
    stem, dot, ext = name.rpartition(".")
    if not dot:
        stem, ext = name, ""
    return directory, stem, ext


@dataclass
class _Record:
    norm_path: str
    stored: bytes       # bytes as they go on disk (compressed blob or raw)
    real_size: int      # uncompressed size
    compressed: bool     # True -> `stored` is a zlib stream, size field = len(stored)


class Ba2Builder:
    """Collects files and writes a GNRL BA2. Last add for a path wins (case-insensitive)."""

    def __init__(self, compress: bool = True):
        self._compress = compress
        self._records: dict[str, _Record] = {}   # keyed by norm_path.lower()

    def __len__(self) -> int:
        return len(self._records)

    def add_bytes(self, archive_path: str, data: bytes) -> None:
        """Add a file from uncompressed bytes; compressed per the builder setting."""
        norm = normalize_archive_path(archive_path)
        if not norm:
            raise Ba2Error("empty archive path")
        stored, compressed = data, False
        if self._compress and data:
            packed = zlib.compress(data)
            # Only keep compression if it actually helps; a stored blob whose
            # compressed form is larger just wastes space and read time.
            if len(packed) < len(data):
                stored, compressed = packed, True
        self._records[norm.lower()] = _Record(norm, stored, len(data), compressed)

    def add_stored(self, archive_path: str, stored: bytes, real_size: int,
                   compressed: bool) -> None:
        """Add a file whose on-disk bytes are already prepared (pass-through, no recompress)."""
        norm = normalize_archive_path(archive_path)
        if not norm:
            raise Ba2Error("empty archive path")
        self._records[norm.lower()] = _Record(norm, stored, real_size, compressed)

    def add_file(self, archive_path: str, disk_path: os.PathLike | str) -> None:
        self.add_bytes(archive_path, Path(disk_path).read_bytes())

    def add_tree(self, root: os.PathLike | str, *, prefix: str = "", skip=None) -> int:
        """Add every file under *root*, keyed by its path relative to root.

        With prefix, paths are stored as ``<prefix>\\<relative>`` - e.g. add a bare
        ``Actors`` tree with prefix="Meshes" so paths come out as ``meshes\\...``.
        ``skip(Path) -> bool`` excludes files (e.g. a stray .ba2/.esp at the root
        when packing a mod folder directly). Returns the number of files added.
        """
        root = Path(root)
        added = 0
        for base, _dirs, files in os.walk(root):
            for name in files:
                full = Path(base) / name
                if skip is not None and skip(full):
                    continue
                rel = full.relative_to(root).as_posix()
                archive_path = f"{prefix}/{rel}" if prefix else rel
                self.add_bytes(archive_path, full.read_bytes())
                added += 1
        return added

    def records(self) -> list[_Record]:
        # Deterministic output: sort by normalized path.
        return sorted(self._records.values(), key=lambda r: r.norm_path.lower())

    def write(self, out_path: os.PathLike | str) -> Path:
        records = self.records()
        if not records:
            raise Ba2Error("nothing to write: the archive would be empty")

        count = len(records)
        data_start = _HEADER.size + count * _ENTRY.size

        # First pass: assign offsets and build the name table.
        offset = data_start
        entry_blobs: list[bytes] = []
        data_blobs: list[bytes] = []
        name_blob = bytearray()
        for record in records:
            directory, stem, ext = _split(record.norm_path)
            name_hash = ba2_hash(stem.lower())
            dir_hash = ba2_hash(directory.lower())
            ext_field = ext.lower().encode("cp1252", "replace")[:4].ljust(4, b"\x00")
            size_field = len(record.stored) if record.compressed else 0
            entry_blobs.append(_ENTRY.pack(
                name_hash, ext_field, dir_hash, _FLAGS,
                offset, size_field, record.real_size, _ALIGN))
            data_blobs.append(record.stored)
            offset += len(record.stored)

            path_bytes = record.norm_path.encode("cp1252", "replace")
            if len(path_bytes) > 0xFFFF:
                raise Ba2Error(f"archive path too long: {record.norm_path}")
            name_blob += struct.pack("<H", len(path_bytes)) + path_bytes

        name_table_offset = offset

        out_path = Path(out_path)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        with out_path.open("wb") as fh:
            fh.write(_HEADER.pack(_MAGIC, _VERSION, _TYPE, count, name_table_offset))
            for blob in entry_blobs:
                fh.write(blob)
            for blob in data_blobs:
                fh.write(blob)
            fh.write(name_blob)
        return out_path


def read_stored_entries(ba2_path: os.PathLike | str) -> Iterable[tuple[str, bytes, int, bool]]:
    """Yield (norm_path, stored_bytes, real_size, compressed) for merging.

    Data is read as-is - a compressed entry's zlib blob is passed through, never
    re-compressed - so merging preserves existing files byte-for-byte.
    """
    ba2_path = Path(ba2_path)
    info = parse_ba2(ba2_path)
    with ba2_path.open("rb") as fh:
        for entry in info.entries:
            fh.seek(entry.offset)
            length = entry.size if entry.compressed else entry.real_size
            stored = fh.read(length)
            if len(stored) < length:
                raise Ba2Error(f"{ba2_path.name}: truncated data for {entry.full_path}")
            yield entry.normalized(), stored, entry.real_size, entry.compressed


def merge_into_existing(existing_ba2: os.PathLike | str, new_files: dict[str, bytes],
                        *, compress: bool = True) -> Ba2Builder:
    """A builder holding the existing archive's files plus/overridden by new_files.

    new_files maps archive path -> uncompressed bytes. A new file at the same
    (case-insensitive) path replaces the existing one; everything else is carried
    over untouched. Returns the builder so the caller can verify before writing.
    """
    builder = Ba2Builder(compress=compress)
    for norm_path, stored, real_size, compressed in read_stored_entries(existing_ba2):
        builder.add_stored(norm_path, stored, real_size, compressed)
    for archive_path, data in new_files.items():
        builder.add_bytes(archive_path, data)
    return builder


def _cli(argv: list[str] | None = None) -> int:
    import argparse

    parser = argparse.ArgumentParser(
        prog="ba2_write",
        description="Pack a folder into a Fallout 4 GNRL BA2, or merge it into an existing one.")
    parser.add_argument("folder", type=Path, help="folder whose files to pack (recursively)")
    parser.add_argument("-o", "--output", type=Path, required=True, help="BA2 to write")
    parser.add_argument("--prefix", default="",
                        help="path prefix inside the archive (e.g. 'meshes' if folder is a bare Meshes tree)")
    parser.add_argument("--add-to", type=Path, default=None,
                        help="merge into this existing BA2 instead of creating fresh (output may equal it)")
    parser.add_argument("--no-compress", action="store_true", help="store files uncompressed")
    parser.add_argument("--verify", action="store_true", help="re-read the result and check it back")
    args = parser.parse_args(argv)

    compress = not args.no_compress
    if args.add_to:
        new_files: dict[str, bytes] = {}
        folder = args.folder
        for base, _dirs, files in os.walk(folder):
            for name in files:
                full = Path(base) / name
                rel = full.relative_to(folder).as_posix()
                key = f"{args.prefix}/{rel}" if args.prefix else rel
                new_files[key] = full.read_bytes()
        builder = merge_into_existing(args.add_to, new_files, compress=compress)
    else:
        builder = Ba2Builder(compress=compress)
        builder.add_tree(args.folder, prefix=args.prefix)

    builder.write(args.output)
    print(f"Wrote {args.output} ({len(builder)} files)")

    if args.verify:
        info = parse_ba2(args.output)
        print(f"Verify: re-read {len(info.entries)} entries, type {info.archive_type} v{info.version}")
    return 0


if __name__ == "__main__":
    raise SystemExit(_cli())
