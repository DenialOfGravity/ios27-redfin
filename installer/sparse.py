"""Pure-Python codecs for Android Sparse Images (.simg) and Google Pixel FBPK radio packs.

Zero external binary dependencies (no simg2img / img2simg required):
  - is_sparse(path) / sparse_to_raw(src, dst) : unpack sparse vendor.img or other Android images
  - raw_to_sparse(src, dst)                   : pack raw APFS rootfs into Android sparse image for fastboot
  - is_fbpk(path) / parse_fbpk(path) / extract_fbpk_entry(src, dst, name) : unpack Pixel radio-*.img
"""

from __future__ import annotations

import os
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

# Android sparse image constants (AOSP system/core/libsparse/sparse_format.h)
SPARSE_HEADER_MAGIC = 0xED26FF3A
SPARSE_HEADER_SIZE = 28
CHUNK_HEADER_SIZE = 12
CHUNK_TYPE_RAW = 0xCAC1
CHUNK_TYPE_FILL = 0xCAC2
CHUNK_TYPE_DONT_CARE = 0xCAC3
CHUNK_TYPE_CRC32 = 0xCAC4

# Google Pixel FBPK v1 header constants (verified against Pixel 5 radio-redfin-g7250-*.img:
# 84-byte pack header + 56-byte entry header = 140 bytes before raw FAT modem image)
FBPK_MAGIC = b"FBPK"
FBPK_HEADER_FMT = "<4sI68sII"  # magic, version, version_str[68], num_entries, total_size (84 B)
FBPK_ENTRY_FMT = "<I36sQII"    # type, name[36], size_u64, next_offset, crc32 (56 B)

ProgressFn = Callable[[int, int], None]


def is_sparse(path: str | Path) -> bool:
    """Return True if path begins with the Android sparse image magic."""
    try:
        with open(path, "rb") as f:
            hdr = f.read(4)
        return len(hdr) == 4 and struct.unpack("<I", hdr)[0] == SPARSE_HEADER_MAGIC
    except OSError:
        return False


def sparse_to_raw(
    src: str | Path,
    dst: str | Path,
    progress: ProgressFn | None = None,
) -> int:
    """Decode an Android sparse image into a raw filesystem image. Returns raw output size."""
    src_p, dst_p = Path(src), Path(dst)
    dst_p.parent.mkdir(parents=True, exist_ok=True)
    with open(src_p, "rb") as fin:
        hdr_bytes = fin.read(SPARSE_HEADER_SIZE)
        if len(hdr_bytes) < SPARSE_HEADER_SIZE:
            raise ValueError(f"{src_p}: truncated sparse header")
        (
            magic,
            major,
            minor,
            file_hdr_sz,
            chunk_hdr_sz,
            blk_sz,
            total_blks,
            total_chunks,
            _checksum,
        ) = struct.unpack("<IHHHHIIII", hdr_bytes)
        if magic != SPARSE_HEADER_MAGIC:
            raise ValueError(f"{src_p}: not an Android sparse image (magic {magic:#x})")
        if major != 1:
            raise ValueError(f"{src_p}: unsupported sparse major version {major}.{minor}")
        if file_hdr_sz > SPARSE_HEADER_SIZE:
            fin.seek(file_hdr_sz - SPARSE_HEADER_SIZE, os.SEEK_CUR)

        total_bytes = total_blks * blk_sz
        written_blocks = 0
        tmp_dst = dst_p.with_suffix(dst_p.suffix + ".part")
        try:
            with open(tmp_dst, "wb") as fout:
                # Pre-size sparsely so DONT_CARE seeks work cleanly even at EOF
                fout.truncate(total_bytes)
                for _ in range(total_chunks):
                    ch_bytes = fin.read(CHUNK_HEADER_SIZE)
                    if len(ch_bytes) < CHUNK_HEADER_SIZE:
                        raise ValueError(f"{src_p}: truncated chunk header")
                    ctype, _res, chunk_blks, total_sz = struct.unpack("<HHII", ch_bytes)
                    if chunk_hdr_sz > CHUNK_HEADER_SIZE:
                        fin.seek(chunk_hdr_sz - CHUNK_HEADER_SIZE, os.SEEK_CUR)
                    data_sz = total_sz - chunk_hdr_sz
                    out_sz = chunk_blks * blk_sz

                    if ctype == CHUNK_TYPE_RAW:
                        if data_sz != out_sz:
                            raise ValueError(f"{src_p}: RAW chunk size mismatch ({data_sz} != {out_sz})")
                        rem = data_sz
                        while rem > 0:
                            buf = fin.read(min(4 * 1024 * 1024, rem))
                            if not buf:
                                raise ValueError(f"{src_p}: unexpected EOF in RAW chunk")
                            fout.write(buf)
                            rem -= len(buf)
                    elif ctype == CHUNK_TYPE_FILL:
                        if data_sz != 4:
                            raise ValueError(f"{src_p}: FILL chunk data_sz={data_sz} != 4")
                        fill_word = fin.read(4)
                        if fill_word == b"\x00\x00\x00\x00":
                            fout.seek(out_sz, os.SEEK_CUR)
                        else:
                            pattern = fill_word * (blk_sz // 4)
                            for _ in range(chunk_blks):
                                fout.write(pattern)
                    elif ctype == CHUNK_TYPE_DONT_CARE:
                        if data_sz != 0:
                            fin.seek(data_sz, os.SEEK_CUR)
                        fout.seek(out_sz, os.SEEK_CUR)
                    elif ctype == CHUNK_TYPE_CRC32:
                        fin.seek(data_sz, os.SEEK_CUR)
                    else:
                        raise ValueError(f"{src_p}: unknown sparse chunk type {ctype:#x}")

                    written_blocks += chunk_blks
                    if progress:
                        progress(written_blocks * blk_sz, total_bytes)
            os.replace(tmp_dst, dst_p)
        except Exception:
            if tmp_dst.exists():
                tmp_dst.unlink(missing_ok=True)
            raise
    return total_bytes


def raw_to_sparse(
    src: str | Path,
    dst: str | Path,
    block_size: int = 4096,
    max_raw_chunk_bytes: int = 64 * 1024 * 1024,
    use_dont_care_for_zeros: bool = True,
    progress: ProgressFn | None = None,
) -> dict[str, int]:
    """Encode a raw image into an Android sparse image (.simg).

    Zero blocks are coalesced into CHUNK_TYPE_DONT_CARE (or FILL=0 if requested),
    dramatically shrinking large sparse APFS images for fastboot flash.
    Returns stats dict: {raw_bytes, sparse_bytes, total_blocks, total_chunks, raw_blocks, skipped_blocks}.
    """
    src_p, dst_p = Path(src), Path(dst)
    raw_size = src_p.stat().st_size
    if raw_size == 0 or raw_size % block_size != 0:
        raise ValueError(f"{src_p}: size {raw_size} must be a non-zero multiple of {block_size}")
    total_blocks = raw_size // block_size
    max_raw_blocks = max(1, max_raw_chunk_bytes // block_size)
    zero_blk = b"\x00" * block_size
    zero_chunk_type = CHUNK_TYPE_DONT_CARE if use_dont_care_for_zeros else CHUNK_TYPE_FILL

    dst_p.parent.mkdir(parents=True, exist_ok=True)
    tmp_dst = dst_p.with_suffix(dst_p.suffix + ".part")

    total_chunks = 0
    raw_blocks_total = 0
    skipped_blocks_total = 0

    try:
        with open(src_p, "rb") as fin, open(tmp_dst, "wb") as fout:
            # Reserve space for the 28-byte file header; fill in total_chunks at end
            fout.write(b"\x00" * SPARSE_HEADER_SIZE)

            pending_zero_blocks = 0
            pending_raw = bytearray()
            pending_raw_blocks = 0
            processed_blocks = 0

            def flush_zeros() -> None:
                nonlocal pending_zero_blocks, total_chunks, skipped_blocks_total
                if pending_zero_blocks == 0:
                    return
                if zero_chunk_type == CHUNK_TYPE_DONT_CARE:
                    fout.write(struct.pack("<HHII", CHUNK_TYPE_DONT_CARE, 0, pending_zero_blocks, CHUNK_HEADER_SIZE))
                else:
                    fout.write(
                        struct.pack("<HHII", CHUNK_TYPE_FILL, 0, pending_zero_blocks, CHUNK_HEADER_SIZE + 4)
                    )
                    fout.write(b"\x00\x00\x00\x00")
                skipped_blocks_total += pending_zero_blocks
                pending_zero_blocks = 0
                total_chunks += 1

            def flush_raw() -> None:
                nonlocal pending_raw_blocks, total_chunks, raw_blocks_total
                if pending_raw_blocks == 0:
                    return
                fout.write(
                    struct.pack(
                        "<HHII",
                        CHUNK_TYPE_RAW,
                        0,
                        pending_raw_blocks,
                        CHUNK_HEADER_SIZE + len(pending_raw),
                    )
                )
                fout.write(pending_raw)
                raw_blocks_total += pending_raw_blocks
                pending_raw.clear()
                pending_raw_blocks = 0
                total_chunks += 1

            # Read in 4 MiB slabs for high throughput
            slab_blocks = max(1, (4 * 1024 * 1024) // block_size)
            slab_bytes = slab_blocks * block_size
            all_zero_slab = b"\x00" * slab_bytes

            while processed_blocks < total_blocks:
                want_blocks = min(slab_blocks, total_blocks - processed_blocks)
                want_bytes = want_blocks * block_size
                buf = fin.read(want_bytes)
                if len(buf) != want_bytes:
                    raise ValueError(f"{src_p}: short read at block {processed_blocks}")

                # Fast-path: whole 4 MiB slab is zero
                if (want_bytes == slab_bytes and buf == all_zero_slab) or (
                    want_bytes < slab_bytes and buf == b"\x00" * want_bytes
                ):
                    flush_raw()
                    pending_zero_blocks += want_blocks
                    processed_blocks += want_blocks
                    if progress:
                        progress(processed_blocks * block_size, raw_size)
                    continue

                mv = memoryview(buf)
                for i in range(want_blocks):
                    blk = mv[i * block_size : (i + 1) * block_size]
                    if blk == zero_blk:
                        flush_raw()
                        pending_zero_blocks += 1
                    else:
                        flush_zeros()
                        pending_raw.extend(blk)
                        pending_raw_blocks += 1
                        if pending_raw_blocks >= max_raw_blocks:
                            flush_raw()
                processed_blocks += want_blocks
                if progress:
                    progress(processed_blocks * block_size, raw_size)

            flush_raw()
            flush_zeros()

            sparse_bytes = fout.tell()
            fout.seek(0)
            fout.write(
                struct.pack(
                    "<IHHHHIIII",
                    SPARSE_HEADER_MAGIC,
                    1,
                    0,
                    SPARSE_HEADER_SIZE,
                    CHUNK_HEADER_SIZE,
                    block_size,
                    total_blocks,
                    total_chunks,
                    0,
                )
            )
        os.replace(tmp_dst, dst_p)
    except Exception:
        if tmp_dst.exists():
            tmp_dst.unlink(missing_ok=True)
        raise

    return {
        "raw_bytes": raw_size,
        "sparse_bytes": sparse_bytes,
        "total_blocks": total_blocks,
        "total_chunks": total_chunks,
        "raw_blocks": raw_blocks_total,
        "skipped_blocks": skipped_blocks_total,
    }


@dataclass(frozen=True)
class FbpkEntry:
    name: str
    entry_type: int
    data_offset: int
    size: int
    crc32: int


def is_fbpk(path: str | Path) -> bool:
    """Return True if path begins with Google Pixel FBPK container magic."""
    try:
        with open(path, "rb") as f:
            return f.read(4) == FBPK_MAGIC
    except OSError:
        return False


def parse_fbpk(path: str | Path) -> tuple[str, list[FbpkEntry]]:
    """Parse a Google Pixel FBPK pack (e.g. radio-redfin-*.img).

    Returns (version_string, [FbpkEntry, ...]).
    """
    p = Path(path)
    file_size = p.stat().st_size
    with open(p, "rb") as f:
        hdr = f.read(struct.calcsize(FBPK_HEADER_FMT))
        if len(hdr) < struct.calcsize(FBPK_HEADER_FMT):
            raise ValueError(f"{p}: truncated FBPK header")
        magic, version, ver_raw, num_entries, _total_sz = struct.unpack(FBPK_HEADER_FMT, hdr)
        if magic != FBPK_MAGIC:
            raise ValueError(f"{p}: not an FBPK file (magic={magic!r})")
        if version != 1:
            raise ValueError(f"{p}: unsupported FBPK version {version}")
        ver_str = ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace")

        entries: list[FbpkEntry] = []
        entry_sz = struct.calcsize(FBPK_ENTRY_FMT)
        pos = len(hdr)
        for _ in range(num_entries):
            f.seek(pos)
            eh = f.read(entry_sz)
            if len(eh) < entry_sz:
                break
            etype, name_raw, size, next_off, crc = struct.unpack(FBPK_ENTRY_FMT, eh)
            name = name_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace")
            data_off = pos + entry_sz
            if data_off + size > file_size:
                raise ValueError(f"{p}: FBPK entry {name!r} exceeds file size")
            entries.append(FbpkEntry(name=name, entry_type=etype, data_offset=data_off, size=size, crc32=crc))
            if next_off <= pos or next_off >= file_size:
                break
            pos = next_off
    return ver_str, entries


def extract_fbpk_entry(src: str | Path, dst: str | Path, entry_name: str = "modem") -> int:
    """Extract a named payload (default 'modem') from an FBPK pack, or copy if already raw FAT."""
    src_p, dst_p = Path(src), Path(dst)
    dst_p.parent.mkdir(parents=True, exist_ok=True)
    if not is_fbpk(src_p):
        # Allow users to pass an already-extracted FAT modem image directly
        with open(src_p, "rb") as f:
            boot = f.read(512)
        if len(boot) == 512 and boot[510:512] == b"\x55\xaa":
            tmp = dst_p.with_suffix(dst_p.suffix + ".part")
            with open(src_p, "rb") as fin, open(tmp, "wb") as fout:
                while True:
                    b = fin.read(4 * 1024 * 1024)
                    if not b:
                        break
                    fout.write(b)
            os.replace(tmp, dst_p)
            return dst_p.stat().st_size
        raise ValueError(f"{src_p}: neither an FBPK radio image nor a FAT filesystem image")

    _, entries = parse_fbpk(src_p)
    target = next((e for e in entries if e.name == entry_name), None)
    if target is None:
        avail = [e.name for e in entries]
        raise ValueError(f"{src_p}: FBPK entry {entry_name!r} not found (available: {avail})")

    tmp = dst_p.with_suffix(dst_p.suffix + ".part")
    try:
        with open(src_p, "rb") as fin, open(tmp, "wb") as fout:
            fin.seek(target.data_offset)
            rem = target.size
            while rem > 0:
                buf = fin.read(min(4 * 1024 * 1024, rem))
                if not buf:
                    raise ValueError(f"{src_p}: unexpected EOF reading FBPK entry {entry_name!r}")
                fout.write(buf)
                rem -= len(buf)
        os.replace(tmp, dst_p)
    except Exception:
        if tmp.exists():
            tmp.unlink(missing_ok=True)
        raise
    return target.size
