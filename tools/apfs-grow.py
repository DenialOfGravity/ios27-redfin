#!/usr/bin/env python3
"""Offline APFS container growth and verification tool (FS-07 Step 4).

Grows an unmounted APFS container image (or block device) into unused trailing
space by committing a crash-atomic copy-on-write APFS checkpoint (xid + 1):
  - Extends nx_block_count and spaceman sm_dev[0] (sm_block_count,
    sm_chunk_count, sm_cib_count, sm_cab_count, sm_free_count).
  - Extends the trailing partial chunk (if any) and appends new all-free
    chunk_info entries across existing/new CIBs (and CABs when enabled).
  - Updates the internal-pool bitmap ring, free-queue B-trees (flushing durable
    xid <= live_xid entries first, matching xnu/src/bsd/miscfs/apfs/apfs_w.c),
    checkpoint data/descriptor rings, live NX superblock, and block 0.
  - Verifies Fletcher-64 checksums and structural invariants before and after.

Supports --check, --dry-run, --target-bytes, --target-blocks, --grow-to-file
(with optional --reserve-bytes), --backup, and --restore.
"""
import argparse
import base64
import hashlib
import json
import os
import stat
import struct
import sys
import zlib

# APFS on-disk constants (matching xnu/src/bsd/miscfs/apfs/apfs_format.h & tools/mkapfs.py)
BS_MIN = 4096
BS_MAX = 65536
NX_MAGIC = b'NXSB'
OID_NX = 1

TYPE_MASK = 0x0000ffff
STORAGE_MASK = 0xc0000000
VIRTUAL = 0x00000000
PHYSICAL = 0x40000000
EPHEMERAL = 0x80000000

T_NX = 0x0001
T_BTREE = 0x0002
T_BTNODE = 0x0003
T_SPACEMAN = 0x0005
T_CAB = 0x0006
T_CIB = 0x0007
T_FREE_QUEUE = 0x0009
T_OMAP = 0x000b
T_CPMAP = 0x000c
T_FS = 0x000d
T_REAPER = 0x0011

BTNODE_ROOT = 0x0001
BTNODE_LEAF = 0x0002
BTNODE_FIXED = 0x0004
BTREE_ALLOW_GHOSTS = 0x0004
BTREE_EPHEMERAL = 0x0008
BTOFF_INVALID = 0xffff

APFS_CHECKPOINT_MAP_LAST = 0x00000001
IP_BM_INDEX_INVALID = 0xffff
IP_BM_TX_MULTIPLIER = 16
SM_MAX_BLOCKS = 16  # apfs_w.c:790 accepts spaceman up to 16 * bs

# Struct offsets (verified against xnu/src/bsd/miscfs/apfs/apfs_format.h)
NX_OFF_MAGIC = 32
NX_OFF_BLOCK_SIZE = 36
NX_OFF_BLOCK_COUNT = 40
NX_OFF_UUID = 72
NX_OFF_NEXT_OID = 88
NX_OFF_NEXT_XID = 96
NX_OFF_XP_DESC_BLOCKS = 104
NX_OFF_XP_DATA_BLOCKS = 108
NX_OFF_XP_DESC_BASE = 112
NX_OFF_XP_DATA_BASE = 120
NX_OFF_XP_DESC_NEXT = 128
NX_OFF_XP_DATA_NEXT = 132
NX_OFF_XP_DESC_INDEX = 136
NX_OFF_XP_DESC_LEN = 140
NX_OFF_XP_DATA_INDEX = 144
NX_OFF_XP_DATA_LEN = 148
NX_OFF_SPACEMAN_OID = 152
NX_OFF_OMAP_OID = 160
NX_OFF_REAPER_OID = 168
NX_OFF_MAX_FS = 180
NX_OFF_FS_OID = 184
NX_OFF_EPH_INFO = 1312

SM_OFF_BLOCK_SIZE = 32
SM_OFF_BLOCKS_PER_CHUNK = 36
SM_OFF_CHUNKS_PER_CIB = 40
SM_OFF_CIBS_PER_CAB = 44
SM_OFF_DEV_MAIN = 48
SM_OFF_DEV_TIER2 = 96
SM_OFF_FLAGS = 144
SM_OFF_IP_BM_TX_MULT = 148
SM_OFF_IP_BLOCK_COUNT = 152
SM_OFF_IP_BM_SIZE = 160
SM_OFF_IP_BM_BLOCK_COUNT = 164
SM_OFF_IP_BM_BASE = 168
SM_OFF_IP_BASE = 176
SM_OFF_FS_RESERVE_BLOCKS = 184
SM_OFF_FS_RESERVE_ALLOC = 192
SM_OFF_FQ_IP = 200
SM_OFF_FQ_MAIN = 240
SM_OFF_FQ_TIER2 = 280
SM_OFF_IP_BM_FREE_HEAD = 320
SM_OFF_IP_BM_FREE_TAIL = 322
SM_OFF_IP_BM_XID_OFF = 324
SM_OFF_IP_BITMAP_OFF = 328
SM_OFF_IP_BM_FREE_NEXT_OFF = 332


class ApfsGrowError(Exception):
    """Raised on any APFS structural, checksum, or safety-policy violation."""


def div_up(a, b):
    return (a + b - 1) // b


def fletcher64(block):
    """Fletcher-64 checksum over 32-bit little-endian words after the 8-byte checksum field."""
    if len(block) < 8 or (len(block) & 3) != 0:
        raise ApfsGrowError(f'invalid block length for Fletcher-64: {len(block)}')
    words = struct.unpack_from(f'<{(len(block) - 8) // 4}I', block, 8)
    s1 = s2 = 0
    for w in words:
        s1 = (s1 + w) % 0xffffffff
        s2 = (s2 + s1) % 0xffffffff
    c1 = 0xffffffff - ((s1 + s2) % 0xffffffff)
    c2 = 0xffffffff - ((s1 + c1) % 0xffffffff)
    return (c2 << 32) | c1


def checksum_ok(block):
    if len(block) < 8 or (len(block) & 3) != 0:
        return False
    return fletcher64(block) == struct.unpack_from('<Q', block, 0)[0]


def seal(obj, oid, xid, otype, subtype=0):
    """Write apfs_obj_phys header and Fletcher-64 checksum in place."""
    struct.pack_into('<QQII', obj, 8, oid, xid, otype, subtype)
    struct.pack_into('<Q', obj, 0, fletcher64(obj))


def parse_size(text):
    """Parse byte count with optional unit suffix (KiB/MiB/GiB/TiB, K/M/G/T, KB/MB/GB/TB)."""
    s = str(text).strip()
    if not s:
        raise ValueError('empty size')
    units = [
        ('tib', 1024 ** 4), ('gib', 1024 ** 3), ('mib', 1024 ** 2), ('kib', 1024),
        ('tb', 1000 ** 4), ('gb', 1000 ** 3), ('mb', 1000 ** 2), ('kb', 1000),
        ('t', 1024 ** 4), ('g', 1024 ** 3), ('m', 1024 ** 2), ('k', 1024),
        ('b', 1),
    ]
    low = s.lower()
    mult = 1
    num_str = low
    for suf, m in units:
        if low.endswith(suf) and len(low) > len(suf):
            mult = m
            num_str = low[:-len(suf)].strip()
            break
    val = float(num_str) if ('.' in num_str) else int(num_str, 0)
    out = int(round(val * mult)) if isinstance(val, float) else val * mult
    if out < 0:
        raise ValueError(f'negative size: {text}')
    return out


def main_fq_node_limit(blocks):
    if blocks < 0x40000:
        r = 1 + (blocks - 1) // 4544
    elif blocks < 0x100000:
        r = 116 + (blocks - 261281) // 2272
    else:
        r = 512
    return 3 if r == 2 else r


def ip_fq_node_limit(chunks):
    r = 3 * (chunks + 751) // 1127 - 1
    return 3 if r == 2 else r


def bit_get(buf, idx):
    return (buf[idx >> 3] >> (idx & 7)) & 1


def bit_set(buf, idx, on):
    if on:
        buf[idx >> 3] |= 1 << (idx & 7)
    else:
        buf[idx >> 3] &= ~(1 << (idx & 7))


def popcount_bits(buf, nbits):
    """Count set bits in buf[0:nbits]."""
    full_bytes = nbits >> 3
    rem = nbits & 7
    total = int.from_bytes(buf[:full_bytes], 'little').bit_count() if full_bytes else 0
    if rem:
        total += (buf[full_bytes] & ((1 << rem) - 1)).bit_count()
    return total


def device_size_of(fd):
    st = os.fstat(fd)
    if stat.S_ISREG(st.st_mode):
        return st.st_size
    if stat.S_ISBLK(st.st_mode):
        cur = os.lseek(fd, 0, os.SEEK_CUR)
        end = os.lseek(fd, 0, os.SEEK_END)
        os.lseek(fd, cur, os.SEEK_SET)
        return end
    raise ApfsGrowError('target must be a regular file or block device')


def pread_exact(fd, offset, length):
    buf = bytearray()
    while len(buf) < length:
        chunk = os.pread(fd, length - len(buf), offset + len(buf))
        if not chunk:
            raise ApfsGrowError(f'short read at offset {offset + len(buf)} (wanted {length} bytes)')
        buf.extend(chunk)
    return bytes(buf)


def pwrite_exact(fd, offset, data):
    view = memoryview(data)
    written = 0
    while written < len(data):
        n = os.pwrite(fd, view[written:], offset + written)
        if n <= 0:
            raise ApfsGrowError(f'short write at offset {offset + written}')
        written += n


class ApfsContainer:
    """Loaded live checkpoint state of an APFS container."""

    def __init__(self, path, writable=False):
        self.path = path
        self.writable = writable
        flags = os.O_RDWR if writable else os.O_RDONLY
        self.fd = os.open(path, flags)
        self.st = os.fstat(self.fd)
        self.is_regular = stat.S_ISREG(self.st.st_mode)
        self.dev_size = device_size_of(self.fd)
        self.warnings = []

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def read_block(self, bno, count=1):
        return pread_exact(self.fd, bno * self.bs, count * self.bs)

    def read_data_ring_obj(self, paddr, size):
        nb = size // self.bs
        out = bytearray(size)
        for k in range(nb):
            at = paddr + k
            if at >= self.xp_data_base + self.xp_data_blocks:
                at -= self.xp_data_blocks
            out[k * self.bs:(k + 1) * self.bs] = self.read_block(at)
        return bytes(out)

    def load_and_verify(self):
        """Parse and deeply verify the live checkpoint, spaceman, queues, CABs/CIBs, and bitmaps."""
        if self.dev_size < BS_MIN * 16:
            raise ApfsGrowError(f'image too small ({self.dev_size} bytes)')
        blk0 = pread_exact(self.fd, 0, BS_MIN)
        magic = blk0[NX_OFF_MAGIC:NX_OFF_MAGIC + 4]
        if magic != NX_MAGIC:
            raise ApfsGrowError(f'block 0 magic is {magic!r}, expected {NX_MAGIC!r}')
        bs = struct.unpack_from('<I', blk0, NX_OFF_BLOCK_SIZE)[0]
        if bs < BS_MIN or bs > BS_MAX or (bs & (bs - 1)) != 0:
            raise ApfsGrowError(f'invalid APFS block size: {bs}')
        self.bs = bs
        if bs != BS_MIN:
            blk0 = self.read_block(0)
        if not checksum_ok(blk0):
            raise ApfsGrowError('block 0 NXSB failed Fletcher-64 checksum')
        self.blk0 = blk0
        blk0_xid = struct.unpack_from('<Q', blk0, 16)[0]
        blk0_bc = struct.unpack_from('<Q', blk0, NX_OFF_BLOCK_COUNT)[0]
        blk0_uuid = blk0[NX_OFF_UUID:NX_OFF_UUID + 16]
        if blk0_bc < 16 or blk0_bc * bs > self.dev_size:
            raise ApfsGrowError(
                f'block 0 claims {blk0_bc} blocks ({blk0_bc * bs} B) > device size {self.dev_size} B'
            )

        desc_blocks, data_blocks, desc_base, data_base = struct.unpack_from('<IIQQ', blk0, NX_OFF_XP_DESC_BLOCKS)
        if desc_blocks == 0 or (desc_blocks & 0x80000000) or (data_blocks & 0x80000000):
            raise ApfsGrowError('non-contiguous checkpoint ring (tree flag set) is not supported')
        if desc_base == 0 or desc_base + desc_blocks > blk0_bc:
            raise ApfsGrowError('checkpoint descriptor ring lies outside container')
        if data_base == 0 or data_blocks == 0 or data_base + data_blocks > blk0_bc:
            raise ApfsGrowError('checkpoint data ring lies outside container')

        # Scan checkpoint descriptor ring for highest-xid valid NXSB
        best_xid = 0
        best_bno = 0
        best_nx = None
        for i in range(desc_blocks):
            bno = desc_base + i
            cand = self.read_block(bno)
            if not checksum_ok(cand):
                continue
            oid, xid, otype, _sub = struct.unpack_from('<QQII', cand, 8)
            if (otype & TYPE_MASK) != T_NX or oid != OID_NX:
                continue
            if cand[NX_OFF_MAGIC:NX_OFF_MAGIC + 4] != NX_MAGIC:
                continue
            if xid > best_xid:
                best_xid = xid
                best_bno = bno
                best_nx = cand

        if best_nx is None:
            raise ApfsGrowError('no valid NXSB found in checkpoint descriptor ring')

        self.live_nx = bytearray(best_nx)
        self.live_nx_bno = best_bno
        self.live_xid = best_xid
        self.nx_uuid = bytes(best_nx[NX_OFF_UUID:NX_OFF_UUID + 16])
        if self.nx_uuid != blk0_uuid:
            raise ApfsGrowError('block 0 UUID does not match live checkpoint NXSB UUID')
        if blk0_xid > best_xid:
            raise ApfsGrowError(f'block 0 xid ({blk0_xid}) exceeds live checkpoint xid ({best_xid})')
        if blk0_xid < best_xid:
            self.warnings.append(f'block 0 xid ({blk0_xid}) lags live checkpoint xid ({best_xid})')

        live_bs = struct.unpack_from('<I', best_nx, NX_OFF_BLOCK_SIZE)[0]
        if live_bs != bs:
            raise ApfsGrowError(f'live NXSB block size ({live_bs}) != block 0 ({bs})')
        self.block_count = struct.unpack_from('<Q', best_nx, NX_OFF_BLOCK_COUNT)[0]
        if self.block_count < 16 or self.block_count * bs > self.dev_size:
            raise ApfsGrowError(
                f'live NXSB claims {self.block_count} blocks ({self.block_count * bs} B) > device size {self.dev_size} B'
            )
        self.nx_next_oid, self.nx_next_xid = struct.unpack_from('<QQ', best_nx, NX_OFF_NEXT_OID)
        if self.nx_next_xid != best_xid + 1:
            raise ApfsGrowError(
                f'live NXSB nx_next_xid ({self.nx_next_xid}) != live_xid + 1 ({best_xid + 1})'
            )

        (
            self.xp_desc_blocks, self.xp_data_blocks, self.xp_desc_base, self.xp_data_base,
            self.xp_desc_next, self.xp_data_next, self.xp_desc_index, self.xp_desc_len,
            self.xp_data_index, self.xp_data_len,
        ) = struct.unpack_from('<IIQQIIIIII', best_nx, NX_OFF_XP_DESC_BLOCKS)

        if (self.xp_desc_blocks, self.xp_data_blocks, self.xp_desc_base, self.xp_data_base) != (
            desc_blocks, data_blocks, desc_base, data_base
        ):
            raise ApfsGrowError('checkpoint ring geometry differs between block 0 and live NXSB')
        if self.xp_desc_len < 2 or self.xp_desc_len > self.xp_desc_blocks:
            raise ApfsGrowError(f'invalid nx_xp_desc_len: {self.xp_desc_len}')
        expected_nx_bno = self.xp_desc_base + (self.xp_desc_index + self.xp_desc_len - 1) % self.xp_desc_blocks
        if expected_nx_bno != best_bno:
            raise ApfsGrowError(
                f'live NXSB at block {best_bno}, expected at descriptor index {expected_nx_bno}'
            )

        self.sm_oid, self.omap_oid, self.reaper_oid = struct.unpack_from('<QQQ', best_nx, NX_OFF_SPACEMAN_OID)
        self.max_fs = struct.unpack_from('<I', best_nx, NX_OFF_MAX_FS)[0]

        # Parse checkpoint map(s)
        self.cpm_entries = []
        self.cpm_by_oid = {}
        max_cpm_entries = (bs - 40) // 40
        for i in range(self.xp_desc_len - 1):
            at = self.xp_desc_base + (self.xp_desc_index + i) % self.xp_desc_blocks
            cpm = self.read_block(at)
            if not checksum_ok(cpm):
                raise ApfsGrowError(f'checkpoint map block {at} failed Fletcher-64 checksum')
            oid, xid, otype, _sub = struct.unpack_from('<QQII', cpm, 8)
            if (otype & TYPE_MASK) != T_CPMAP or xid != best_xid or oid != at:
                raise ApfsGrowError(f'checkpoint map block {at} has unexpected header')
            cpm_flags, cpm_count = struct.unpack_from('<II', cpm, 32)
            if cpm_count > max_cpm_entries:
                raise ApfsGrowError(f'checkpoint map block {at} count {cpm_count} > {max_cpm_entries}')
            if i == self.xp_desc_len - 2 and not (cpm_flags & APFS_CHECKPOINT_MAP_LAST):
                raise ApfsGrowError(f'final checkpoint map block {at} missing APFS_CHECKPOINT_MAP_LAST')
            for m in range(cpm_count):
                c_type, c_sub, c_size, _pad, c_fs_oid, c_oid, c_paddr = struct.unpack_from(
                    '<IIIIQQQ', cpm, 40 + 40 * m
                )
                if c_size == 0 or c_size % bs != 0:
                    raise ApfsGrowError(f'invalid cpm entry size {c_size} for oid {c_oid}')
                ent = {
                    'type': c_type, 'subtype': c_sub, 'size': c_size,
                    'fs_oid': c_fs_oid, 'oid': c_oid, 'paddr': c_paddr,
                }
                self.cpm_entries.append(ent)
                self.cpm_by_oid[c_oid] = ent

        # Load spaceman & reaper
        if self.sm_oid not in self.cpm_by_oid:
            raise ApfsGrowError('spaceman OID missing from checkpoint map')
        sm_ent = self.cpm_by_oid[self.sm_oid]
        self.sm_size = sm_ent['size']
        if self.sm_size > SM_MAX_BLOCKS * bs:
            raise ApfsGrowError(f'spaceman size {self.sm_size} exceeds {SM_MAX_BLOCKS} blocks')
        sm_raw = self.read_data_ring_obj(sm_ent['paddr'], self.sm_size)
        if not checksum_ok(sm_raw):
            raise ApfsGrowError('spaceman failed Fletcher-64 checksum')
        self.sm = bytearray(sm_raw)

        if self.reaper_oid not in self.cpm_by_oid:
            raise ApfsGrowError('reaper OID missing from checkpoint map')
        reap_ent = self.cpm_by_oid[self.reaper_oid]
        reap_raw = self.read_data_ring_obj(reap_ent['paddr'], reap_ent['size'])
        if not checksum_ok(reap_raw):
            raise ApfsGrowError('reaper failed Fletcher-64 checksum')
        self.reaper = bytearray(reap_raw)

        # Parse spaceman header
        (
            self.sm_block_size, self.sm_bpc, self.sm_chunks_per_cib, self.sm_cibs_per_cab
        ) = struct.unpack_from('<IIII', self.sm, SM_OFF_BLOCK_SIZE)
        if self.sm_block_size != bs or self.sm_bpc != bs * 8:
            raise ApfsGrowError(
                f'unexpected spaceman geometry: block_size={self.sm_block_size}, bpc={self.sm_bpc}'
            )
        if self.sm_chunks_per_cib != (bs - 40) // 32 or self.sm_cibs_per_cab != (bs - 40) // 8:
            raise ApfsGrowError(
                f'unexpected CIB/CAB capacities: chunks_per_cib={self.sm_chunks_per_cib}, '
                f'cibs_per_cab={self.sm_cibs_per_cab}'
            )

        (
            self.sm_block_count, self.sm_chunk_count, self.sm_cib_count, self.sm_cab_count,
            self.sm_free_count, self.sm_addr_offset, _sm_res1, _sm_res2
        ) = struct.unpack_from('<QQIIQIIQ', self.sm, SM_OFF_DEV_MAIN)
        tier2_bc = struct.unpack_from('<Q', self.sm, SM_OFF_DEV_TIER2)[0]
        if tier2_bc != 0:
            raise ApfsGrowError('Fusion / tier-2 containers are not supported')

        if self.sm_block_count != self.block_count:
            raise ApfsGrowError(
                f'spaceman sm_block_count ({self.sm_block_count}) != nx_block_count ({self.block_count})'
            )
        exp_chunks = div_up(self.block_count, self.sm_bpc)
        if self.sm_chunk_count != exp_chunks:
            raise ApfsGrowError(
                f'spaceman sm_chunk_count ({self.sm_chunk_count}) != expected ({exp_chunks})'
            )
        exp_cibs = div_up(exp_chunks, self.sm_chunks_per_cib)
        if self.sm_cib_count != exp_cibs:
            raise ApfsGrowError(
                f'spaceman sm_cib_count ({self.sm_cib_count}) != expected ({exp_cibs})'
            )

        (
            self.sm_flags, self.sm_ip_bm_tx_mult, self.sm_ip_block_count,
            self.sm_ip_bm_size, self.sm_ip_bm_block_count,
            self.sm_ip_bm_base, self.sm_ip_base,
            self.sm_fs_reserve_blocks, self.sm_fs_reserve_alloc
        ) = struct.unpack_from('<IIQIIQQQQ', self.sm, SM_OFF_FLAGS)

        if self.sm_ip_bm_size == 0 or self.sm_ip_bm_size > 16:
            raise ApfsGrowError(f'invalid sm_ip_bm_size_in_blocks: {self.sm_ip_bm_size}')
        if self.sm_ip_block_count > self.sm_ip_bm_size * bs * 8:
            raise ApfsGrowError('sm_ip_block_count exceeds IP bitmap capacity')
        if self.sm_ip_bm_block_count < self.sm_ip_bm_size + 1:
            raise ApfsGrowError('sm_ip_bm_block_count has no free ring slots')
        if self.sm_ip_base + self.sm_ip_block_count > self.block_count:
            raise ApfsGrowError('internal pool extends past container end')
        if self.sm_ip_bm_base + self.sm_ip_bm_block_count > self.block_count:
            raise ApfsGrowError('internal pool bitmap ring extends past container end')

        (
            self.sm_ip_bm_free_head, self.sm_ip_bm_free_tail,
            self.sm_ip_bm_xid_off, self.sm_ip_bitmap_off, self.sm_ip_bm_free_next_off
        ) = struct.unpack_from('<HHIII', self.sm, SM_OFF_IP_BM_FREE_HEAD)

        # Load & verify IP bitmap + ring pointers
        self.ip_bm_slots = []
        self.ipbm = bytearray(self.sm_ip_bm_size * bs)
        for i in range(self.sm_ip_bm_size):
            slot = struct.unpack_from('<H', self.sm, self.sm_ip_bitmap_off + 2 * i)[0]
            if slot >= self.sm_ip_bm_block_count:
                raise ApfsGrowError(f'IP bitmap slot {slot} out of range ({self.sm_ip_bm_block_count})')
            self.ip_bm_slots.append(slot)
            self.ipbm[i * bs:(i + 1) * bs] = self.read_block(self.sm_ip_bm_base + slot)

        self._verify_ip_bm_ring()

        # Parse free queues (IP and MAIN)
        self.fq_meta = []
        self.fq_entries = [[], []]
        self.fq_oids_used = set()
        for q, off in enumerate((SM_OFF_FQ_IP, SM_OFF_FQ_MAIN)):
            sfq_count, sfq_oid, sfq_oldest, sfq_limit, _p16, _p32, _res = struct.unpack_from('<QQQHHIQ', self.sm, off)
            self.fq_meta.append({
                'count': sfq_count, 'tree_oid': sfq_oid, 'oldest_xid': sfq_oldest, 'limit': sfq_limit,
            })
            if sfq_oid != 0:
                recs = self._read_fq_tree(sfq_oid)
                self.fq_entries[q] = recs
                tot = sum(c for _x, _p, c in recs)
                if tot != sfq_count:
                    raise ApfsGrowError(f'free queue {q} block sum ({tot}) != sfq_count ({sfq_count})')

        # Preserve any extra ephemeral objects beyond reaper, spaceman, and free-queue nodes
        known_eph = {self.sm_oid, self.reaper_oid} | self.fq_oids_used
        self.extra_ephs = []
        for ent in self.cpm_entries:
            if ent['oid'] not in known_eph:
                raw = self.read_data_ring_obj(ent['paddr'], ent['size'])
                if not checksum_ok(raw):
                    raise ApfsGrowError(f"ephemeral object oid {ent['oid']} failed Fletcher-64 checksum")
                self.extra_ephs.append((ent, bytearray(raw)))

        # Parse CABs (if any) and CIBs
        self.cabs = []  # list of {'addr': paddr, 'cib_addrs': [...]}
        cib_addrs = []
        ip_live_addrs = set()
        if self.sm_cab_count > 0:
            if self.sm_addr_offset + 8 * self.sm_cab_count > self.sm_size:
                raise ApfsGrowError('CAB address array runs past end of spaceman')
            for k in range(self.sm_cab_count):
                cab_addr = struct.unpack_from('<Q', self.sm, self.sm_addr_offset + 8 * k)[0]
                self._check_in_ip(cab_addr, 'CAB')
                if cab_addr in ip_live_addrs:
                    raise ApfsGrowError(f'duplicate IP address {cab_addr} for CAB {k}')
                ip_live_addrs.add(cab_addr)
                cab_blk = self.read_block(cab_addr)
                if not checksum_ok(cab_blk):
                    raise ApfsGrowError(f'CAB {k} at block {cab_addr} failed Fletcher-64 checksum')
                oid, _xid, otype, _sub = struct.unpack_from('<QQII', cab_blk, 8)
                if (otype & TYPE_MASK) != T_CAB or oid != cab_addr:
                    raise ApfsGrowError(f'CAB {k} at block {cab_addr} has invalid header')
                cab_idx, cab_cnt = struct.unpack_from('<II', cab_blk, 32)
                if cab_idx != k or cab_cnt > self.sm_cibs_per_cab:
                    raise ApfsGrowError(f'CAB {k} invalid index/count ({cab_idx}, {cab_cnt})')
                addrs = list(struct.unpack_from(f'<{cab_cnt}Q', cab_blk, 40))
                self.cabs.append({'addr': cab_addr, 'cib_addrs': addrs, 'dirty': False})
                cib_addrs.extend(addrs)
            if len(cib_addrs) != self.sm_cib_count:
                raise ApfsGrowError(
                    f'CABs reference {len(cib_addrs)} CIBs != sm_cib_count ({self.sm_cib_count})'
                )
        else:
            if self.sm_addr_offset + 8 * self.sm_cib_count > self.sm_size:
                raise ApfsGrowError('CIB address array runs past end of spaceman')
            cib_addrs = list(struct.unpack_from(f'<{self.sm_cib_count}Q', self.sm, self.sm_addr_offset))

        self.cibs = []  # list of {'addr': paddr, 'chunks': [dict], 'dirty': False}
        self.chunks = []
        free_sum = 0
        ch_idx = 0
        for c, cib_addr in enumerate(cib_addrs):
            self._check_in_ip(cib_addr, f'CIB {c}')
            if cib_addr in ip_live_addrs:
                raise ApfsGrowError(f'duplicate IP address {cib_addr} for CIB {c}')
            ip_live_addrs.add(cib_addr)
            cib_blk = self.read_block(cib_addr)
            if not checksum_ok(cib_blk):
                raise ApfsGrowError(f'CIB {c} at block {cib_addr} failed Fletcher-64 checksum')
            oid, _xid, otype, _sub = struct.unpack_from('<QQII', cib_blk, 8)
            if (otype & TYPE_MASK) != T_CIB or oid != cib_addr:
                raise ApfsGrowError(f'CIB {c} at block {cib_addr} has invalid header')
            cib_index, cib_cnt = struct.unpack_from('<II', cib_blk, 32)
            exp_cnt = min(self.sm_chunks_per_cib, self.sm_chunk_count - c * self.sm_chunks_per_cib)
            if cib_index != c or cib_cnt != exp_cnt:
                raise ApfsGrowError(f'CIB {c} has index={cib_index} count={cib_cnt}, expected ({c}, {exp_cnt})')
            cib_chunks = []
            for i in range(cib_cnt):
                ci_xid, ci_addr, ci_bc, ci_fc, ci_bm = struct.unpack_from('<QQIIQ', cib_blk, 40 + 32 * i)
                exp_addr = ch_idx * self.sm_bpc
                exp_bc = min(self.sm_bpc, self.block_count - exp_addr)
                if ci_addr != exp_addr or ci_bc != exp_bc:
                    raise ApfsGrowError(
                        f'chunk {ch_idx} addr/count ({ci_addr}, {ci_bc}) != expected ({exp_addr}, {exp_bc})'
                    )
                if ci_fc > ci_bc:
                    raise ApfsGrowError(f'chunk {ch_idx} free_count ({ci_fc}) > block_count ({ci_bc})')
                bm_data = None
                if ci_bm == 0:
                    if ci_fc != ci_bc:
                        raise ApfsGrowError(
                            f'chunk {ch_idx} has no bitmap (0) but free_count ({ci_fc}) != block_count ({ci_bc})'
                        )
                else:
                    self._check_in_ip(ci_bm, f'chunk {ch_idx} bitmap')
                    if ci_bm in ip_live_addrs:
                        raise ApfsGrowError(f'duplicate IP address {ci_bm} for chunk {ch_idx} bitmap')
                    ip_live_addrs.add(ci_bm)
                    bm_data = bytearray(self.read_block(ci_bm))
                    used_bits = popcount_bits(bm_data, ci_bc)
                    if ci_bc - used_bits != ci_fc:
                        raise ApfsGrowError(
                            f'chunk {ch_idx} bitmap popcount mismatch: {ci_bc - used_bits} free != ci_free_count {ci_fc}'
                        )
                ch_obj = {
                    'index': ch_idx,
                    'xid': ci_xid,
                    'addr': ci_addr,
                    'block_count': ci_bc,
                    'free_count': ci_fc,
                    'bitmap_addr': ci_bm,
                    'bitmap': bm_data,
                    'bitmap_dirty': False,
                }
                cib_chunks.append(ch_obj)
                self.chunks.append(ch_obj)
                free_sum += ci_fc
                ch_idx += 1
            self.cibs.append({'addr': cib_addr, 'chunks': cib_chunks, 'dirty': False})

        if free_sum != self.sm_free_count:
            raise ApfsGrowError(f'sum of chunk free counts ({free_sum}) != sm_free_count ({self.sm_free_count})')

        # Verify IP free queue entries and IP bitmap exact consistency
        ip_fq_addrs = set()
        for qxid, qpaddr, qcnt in self.fq_entries[0]:
            if qxid > self.live_xid:
                raise ApfsGrowError(f'IP free queue entry xid {qxid} > live_xid {self.live_xid}')
            for a in range(qpaddr, qpaddr + qcnt):
                self._check_in_ip(a, 'IP free-queue entry')
                if a in ip_live_addrs:
                    raise ApfsGrowError(f'IP block {a} is both live and in APFS_SFQ_IP')
                ip_fq_addrs.add(a)
        ip_used_bits = popcount_bits(self.ipbm, self.sm_ip_block_count)
        if ip_used_bits != len(ip_live_addrs) + len(ip_fq_addrs):
            self.warnings.append(
                f'IP bitmap popcount ({ip_used_bits}) != live ({len(ip_live_addrs)}) + queued ({len(ip_fq_addrs)})'
            )

        # Verify MAIN free queue entries are currently marked used in main bitmaps
        for qxid, qpaddr, qcnt in self.fq_entries[1]:
            if qxid > self.live_xid:
                raise ApfsGrowError(f'MAIN free queue entry xid {qxid} > live_xid {self.live_xid}')
            if qpaddr + qcnt > self.block_count:
                raise ApfsGrowError(f'MAIN free queue extent {qpaddr}+{qcnt} past container end')
            for a in range(qpaddr, qpaddr + qcnt):
                if not self._main_bit_is_set(a):
                    raise ApfsGrowError(f'MAIN free queue block {a} is not marked used in chunk bitmap')

        # Verify container metadata ranges are marked used in main chunk bitmaps
        for label, start, cnt in (
            ('block 0', 0, 1),
            ('checkpoint desc ring', self.xp_desc_base, self.xp_desc_blocks),
            ('checkpoint data ring', self.xp_data_base, self.xp_data_blocks),
            ('IP bitmap ring', self.sm_ip_bm_base, self.sm_ip_bm_block_count),
            ('internal pool', self.sm_ip_base, self.sm_ip_block_count),
        ):
            for a in range(start, start + cnt):
                if not self._main_bit_is_set(a):
                    raise ApfsGrowError(f'metadata block {a} ({label}) is not marked used in main bitmap')

    def _main_bit_is_set(self, addr):
        ch = self.chunks[addr // self.sm_bpc]
        if ch['bitmap'] is None:
            return False
        return bool(bit_get(ch['bitmap'], addr % self.sm_bpc))

    def _check_in_ip(self, addr, what):
        if addr < self.sm_ip_base or addr >= self.sm_ip_base + self.sm_ip_block_count:
            raise ApfsGrowError(
                f'{what} block {addr} outside internal pool [{self.sm_ip_base}, '
                f'{self.sm_ip_base + self.sm_ip_block_count})'
            )
        if not bit_get(self.ipbm, addr - self.sm_ip_base):
            raise ApfsGrowError(f'{what} block {addr} is not marked used in IP bitmap')

    def _verify_ip_bm_ring(self):
        n_total = self.sm_ip_bm_block_count
        if self.sm_ip_bm_free_next_off + 2 * n_total > self.sm_size:
            raise ApfsGrowError('IP bitmap free-next ring runs past end of spaceman')
        nexts = list(struct.unpack_from(f'<{n_total}H', self.sm, self.sm_ip_bm_free_next_off))
        active = set(self.ip_bm_slots)
        if len(active) != self.sm_ip_bm_size:
            raise ApfsGrowError('duplicate active IP bitmap ring slots')
        if self.sm_ip_bm_free_head >= n_total or self.sm_ip_bm_free_tail >= n_total:
            raise ApfsGrowError('IP bitmap ring free head/tail out of range')
        seen_free = set()
        cur = self.sm_ip_bm_free_head
        last = cur
        while cur != IP_BM_INDEX_INVALID:
            if cur >= n_total or cur in seen_free or cur in active:
                raise ApfsGrowError(f'corrupt IP bitmap free-next ring at slot {cur}')
            seen_free.add(cur)
            last = cur
            cur = nexts[cur]
        if last != self.sm_ip_bm_free_tail:
            raise ApfsGrowError(
                f'IP bitmap free ring ends at {last}, expected tail {self.sm_ip_bm_free_tail}'
            )
        if len(seen_free) + len(active) != n_total:
            raise ApfsGrowError(
                f'IP bitmap ring accounts for {len(seen_free) + len(active)} of {n_total} slots'
            )

    def _read_fq_tree(self, oid, depth=0):
        if depth > 8:
            raise ApfsGrowError('free queue B-tree depth exceeds limit')
        if oid not in self.cpm_by_oid:
            raise ApfsGrowError(f'free queue node oid {oid} not in checkpoint map')
        ent = self.cpm_by_oid[oid]
        self.fq_oids_used.add(oid)
        blk = self.read_data_ring_obj(ent['paddr'], ent['size'])
        if not checksum_ok(blk):
            raise ApfsGrowError(f'free queue node oid {oid} failed Fletcher-64 checksum')
        b_oid, _xid, otype, subtype = struct.unpack_from('<QQII', blk, 8)
        if b_oid != oid or (otype & TYPE_MASK) not in (T_BTREE, T_BTNODE) or subtype != T_FREE_QUEUE:
            raise ApfsGrowError(f'free queue node oid {oid} has invalid header')
        flags, level, nkeys = struct.unpack_from('<HHI', blk, 32)
        toc_off, toc_len = struct.unpack_from('<HH', blk, 40)
        key_base = 56 + toc_off + toc_len
        val_end = self.bs - (40 if (flags & BTNODE_ROOT) else 0)
        fixed = bool(flags & BTNODE_FIXED)
        recs = []
        for i in range(nkeys):
            if fixed:
                koff, voff = struct.unpack_from('<HH', blk, 56 + toc_off + 4 * i)
                klen = 16
                vlen = 0 if voff == BTOFF_INVALID else 8
            else:
                koff, klen, voff, vlen = struct.unpack_from('<HHHH', blk, 56 + toc_off + 8 * i)
            if klen != 16 or key_base + koff + 16 > val_end:
                raise ApfsGrowError(f'free queue node oid {oid} key {i} out of bounds')
            xid, paddr = struct.unpack_from('<QQ', blk, key_base + koff)
            if level > 0:
                if voff == BTOFF_INVALID or vlen != 8 or val_end - voff + 8 > val_end:
                    raise ApfsGrowError(f'free queue index node oid {oid} val {i} invalid')
                child_oid = struct.unpack_from('<Q', blk, val_end - voff)[0]
                recs.extend(self._read_fq_tree(child_oid, depth + 1))
            else:
                if voff == BTOFF_INVALID or vlen == 0:
                    count = 1
                else:
                    if vlen != 8 or val_end - voff + 8 > val_end:
                        raise ApfsGrowError(f'free queue leaf node oid {oid} val {i} invalid')
                    count = struct.unpack_from('<Q', blk, val_end - voff)[0]
                recs.append((xid, paddr, count))
        return recs

    def summary(self):
        return {
            'path': self.path,
            'device_bytes': self.dev_size,
            'block_size': self.bs,
            'uuid': self.nx_uuid.hex(),
            'xid': self.live_xid,
            'live_nx_bno': self.live_nx_bno,
            'block_count': self.block_count,
            'container_bytes': self.block_count * self.bs,
            'free_blocks': self.sm_free_count,
            'free_bytes': self.sm_free_count * self.bs,
            'chunks': self.sm_chunk_count,
            'cibs': self.sm_cib_count,
            'cabs': self.sm_cab_count,
            'ip_base': self.sm_ip_base,
            'ip_blocks': self.sm_ip_block_count,
            'ip_used': popcount_bits(self.ipbm, self.sm_ip_block_count),
            'fq_ip_blocks': self.fq_meta[0]['count'],
            'fq_main_blocks': self.fq_meta[1]['count'],
            'warnings': list(self.warnings),
        }

    # ------------------------------------------------------------------ grow

    def _ip_alloc_one(self, ipbm, ip_base, ip_blocks):
        for i in range(ip_blocks):
            if not bit_get(ipbm, i):
                bit_set(ipbm, i, True)
                return ip_base + i
        raise ApfsGrowError('internal pool exhausted while allocating COW block')

    def _build_fq_tree(self, tree_oid, entries, limit, next_oid_box, new_xid):
        """Build an ephemeral free-queue B-tree matching apfs_w.c fq_build()."""
        entries = sorted(entries, key=lambda e: (e[0], e[1]))
        lv = [(struct.pack('<QQ', xid, paddr), cnt, cnt == 1) for xid, paddr, cnt in entries]
        level = 0
        nodes = 0
        eph_list = []

        def fits_count(n_items, n_bytes, is_root):
            # Exact space check matching apfs_enode_fits() for fixed 16/8 nodes
            avail = self.bs - 56 - (40 if is_root else 0)
            toc = ((self.bs - 56) // (16 + 8 + 4)) * 4
            return toc + n_bytes <= avail and n_items * 4 <= toc

        while True:
            total_bytes = sum(16 if g else 24 for _k, _v, g in lv)
            is_root = fits_count(len(lv), total_bytes, True)
            up = []
            emitted = 0
            i = 0
            while i < len(lv) or (is_root and emitted == 0):
                start_i = i
                cur = []
                cur_bytes = 0
                while i < len(lv):
                    eb = 16 if lv[i][2] else 24
                    if cur and not fits_count(len(cur) + 1, cur_bytes + eb, is_root):
                        break
                    cur.append(lv[i])
                    cur_bytes += eb
                    i += 1
                if i == start_i and len(lv) > 0:
                    raise ApfsGrowError('free queue record does not fit in B-tree node')
                blk = bytearray(self.bs)
                flags = (BTNODE_ROOT if is_root else 0) | BTNODE_FIXED | (BTNODE_LEAF if level == 0 else 0)
                val_end = self.bs - (40 if is_root else 0)
                toc_len = ((self.bs - 56) // (16 + 8 + 4)) * 4
                key_base = 56 + toc_len
                koff = 0
                voff = 0
                for idx, (k, v, ghost) in enumerate(cur):
                    blk[key_base + koff:key_base + koff + 16] = k
                    if ghost and level == 0:
                        struct.pack_into('<HH', blk, 56 + 4 * idx, koff, BTOFF_INVALID)
                    else:
                        voff += 8
                        struct.pack_into('<Q', blk, val_end - voff, v)
                        struct.pack_into('<HH', blk, 56 + 4 * idx, koff, voff)
                    koff += 16
                free_len = val_end - voff - (key_base + koff)
                if free_len < 0:
                    raise ApfsGrowError('free queue B-tree node overflow')
                struct.pack_into('<HHI', blk, 32, flags, level, len(cur))
                struct.pack_into(
                    '<HHHHHHHH', blk, 40, 0, toc_len, koff, free_len,
                    BTOFF_INVALID, 0, BTOFF_INVALID, 0
                )
                nodes += 1
                if is_root:
                    struct.pack_into(
                        '<IIIIIIQQ', blk, self.bs - 40,
                        BTREE_EPHEMERAL | BTREE_ALLOW_GHOSTS, self.bs, 16, 8, 16, 8,
                        len(entries), nodes
                    )
                    oid = tree_oid
                    otype = EPHEMERAL | T_BTREE
                else:
                    oid = next_oid_box[0]
                    next_oid_box[0] += 1
                    otype = EPHEMERAL | T_BTNODE
                seal(blk, oid, new_xid, otype, T_FREE_QUEUE)
                eph_list.append((oid, otype, T_FREE_QUEUE, bytes(blk)))
                if not is_root:
                    up.append((lv[start_i][0], oid, False))
                emitted += 1
            if is_root:
                break
            lv = up
            level += 1
            if level > 8:
                raise ApfsGrowError('free queue B-tree too tall')

        if limit != 0 and nodes > limit:
            raise ApfsGrowError(
                f'free queue tree needs {nodes} nodes, exceeding sfq_tree_node_limit={limit}'
            )
        total_blocks = sum(c for _x, _p, c in entries)
        oldest_xid = entries[0][0] if entries else 0
        return eph_list, total_blocks, oldest_xid

    def plan_grow(self, target_blocks, *, extend_file=False, allow_cab=False, relocate_ip=False):
        """Plan a crash-atomic grow to target_blocks without writing anything."""
        if target_blocks < self.block_count:
            raise ApfsGrowError(
                f'shrinking is not supported: target {target_blocks} blocks < current {self.block_count} blocks'
            )
        if target_blocks == self.block_count:
            return {'noop': True, 'old_blocks': self.block_count, 'new_blocks': target_blocks}

        target_bytes = target_blocks * self.bs
        need_extend = target_bytes > self.dev_size
        if need_extend:
            if not extend_file or not self.is_regular:
                raise ApfsGrowError(
                    f'target size {target_bytes} B ({target_blocks} blocks) exceeds '
                    f'image/device size {self.dev_size} B'
                    + (' (pass --extend-file for regular files)' if self.is_regular else '')
                )

        old_bc = self.block_count
        new_bc = target_blocks
        bpc = self.sm_bpc
        new_xid = self.live_xid + 1
        new_chunks = div_up(new_bc, bpc)
        new_cibs = div_up(new_chunks, self.sm_chunks_per_cib)

        if self.sm_cab_count == 0 and new_cibs <= self.sm_cibs_per_cab:
            new_cabs = 0
        else:
            if not allow_cab:
                raise ApfsGrowError(
                    f'growing to {new_cibs} CIBs requires CABs (sm_cab_count > 0), '
                    'which sweet_apfs (apfs_w.c) rejects with ENOTSUP; pass --allow-cab to override'
                )
            new_cabs = div_up(new_cibs, self.sm_cibs_per_cab)

        # Deep-copy mutable in-memory structures for planning
        ipbm = bytearray(self.ipbm)
        ip_base = self.sm_ip_base
        ip_blocks = self.sm_ip_block_count
        ip_bm_base = self.sm_ip_bm_base
        ip_bm_size = self.sm_ip_bm_size
        ip_bm_block_count = self.sm_ip_bm_block_count
        sm = bytearray(self.sm)
        sm_size = self.sm_size
        sm_addr_off = self.sm_addr_offset
        sm_free_count = self.sm_free_count
        next_oid_box = [self.nx_next_oid]

        chunks = []
        for ch in self.chunks:
            chunks.append({
                'index': ch['index'],
                'xid': ch['xid'],
                'addr': ch['addr'],
                'block_count': ch['block_count'],
                'free_count': ch['free_count'],
                'bitmap_addr': ch['bitmap_addr'],
                'bitmap': bytearray(ch['bitmap']) if ch['bitmap'] is not None else None,
                'bitmap_dirty': False,
            })
        cibs = []
        for c, cib in enumerate(self.cibs):
            start_i = c * self.sm_chunks_per_cib
            end_i = start_i + len(cib['chunks'])
            cibs.append({'addr': cib['addr'], 'chunks': chunks[start_i:end_i], 'dirty': False})
        cabs = [
            {'addr': cab['addr'], 'cib_addrs': list(cab['cib_addrs']), 'dirty': False}
            for cab in self.cabs
        ]

        # 1. Flush durable free-queue entries (xid <= live_xid), mirroring apfs_w_open()
        for _qxid, qpaddr, qcnt in self.fq_entries[0]:
            for a in range(qpaddr, qpaddr + qcnt):
                bit_set(ipbm, a - ip_base, False)
        for _qxid, qpaddr, qcnt in self.fq_entries[1]:
            for a in range(qpaddr, qpaddr + qcnt):
                ch_i = a // bpc
                ch = chunks[ch_i]
                if ch['bitmap'] is None:
                    raise ApfsGrowError(f'MAIN free queue references chunk {ch_i} without bitmap')
                bit_set(ch['bitmap'], a % bpc, False)
                ch['bitmap_dirty'] = True
                ch['free_count'] += 1
                ch['xid'] = new_xid
                cibs[ch_i // self.sm_chunks_per_cib]['dirty'] = True
                sm_free_count += 1

        fq_ip_new = []
        fq_main_new = []

        # 2. Extend trailing partial chunk (if any) and append new all-free chunks
        if old_bc % bpc != 0:
            last_ch = chunks[-1]
            old_cnt = last_ch['block_count']
            new_cnt = min(bpc, new_bc - last_ch['addr'])
            delta = new_cnt - old_cnt
            if delta > 0:
                if last_ch['bitmap'] is not None:
                    for bit in range(old_cnt, new_cnt):
                        if bit_get(last_ch['bitmap'], bit):
                            bit_set(last_ch['bitmap'], bit, False)
                            last_ch['bitmap_dirty'] = True
                last_ch['block_count'] = new_cnt
                last_ch['free_count'] += delta
                last_ch['xid'] = new_xid
                sm_free_count += delta
                cibs[last_ch['index'] // self.sm_chunks_per_cib]['dirty'] = True

        for ch_i in range(len(chunks), new_chunks):
            start = ch_i * bpc
            cnt = min(bpc, new_bc - start)
            ch = {
                'index': ch_i,
                'xid': new_xid,
                'addr': start,
                'block_count': cnt,
                'free_count': cnt,
                'bitmap_addr': 0,
                'bitmap': None,
                'bitmap_dirty': False,
            }
            chunks.append(ch)
            cib_i = ch_i // self.sm_chunks_per_cib
            if cib_i >= len(cibs):
                cibs.append({'addr': 0, 'chunks': [], 'dirty': True})
            cibs[cib_i]['chunks'].append(ch)
            cibs[cib_i]['dirty'] = True
            sm_free_count += cnt

        # 3. Check internal pool capacity & optionally relocate IP into newly added space
        steady_ip_need = new_chunks + new_cibs + new_cabs
        cow_margin = min(steady_ip_need, 16)
        min_safe_ip = steady_ip_need + cow_margin
        ip_relocated = False
        ip_bm_relocated = False

        if ip_blocks < min_safe_ip:
            if not relocate_ip:
                raise ApfsGrowError(
                    f'existing internal pool ({ip_blocks} blocks) is too small for '
                    f'{new_chunks} chunks + {new_cibs} CIBs (+{cow_margin} COW margin = {min_safe_ip} blocks); '
                    'pass --relocate-ip to relocate the internal pool into newly added free space'
                )
            ip_relocated = True
            old_ip_base, old_ip_blocks = ip_base, ip_blocks
            old_ip_bm_base, old_ip_bm_block_count = ip_bm_base, ip_bm_block_count
            new_ip_blocks = max(steady_ip_need * 3, 16)
            new_ip_bm_size = div_up(new_ip_blocks, bpc)
            new_ip_bm_block_count = IP_BM_TX_MULTIPLIER * new_ip_bm_size
            ip_bm_relocated = (new_ip_bm_size > ip_bm_size)
            tail_need = new_ip_blocks + (new_ip_bm_block_count if ip_bm_relocated else 0)
            if new_bc - old_bc < tail_need:
                raise ApfsGrowError(
                    f'not enough newly added blocks ({new_bc - old_bc}) to relocate internal pool ({tail_need} blocks)'
                )
            alloc_start = new_bc - tail_need
            if ip_bm_relocated:
                ip_bm_base = alloc_start
                ip_bm_size = new_ip_bm_size
                ip_bm_block_count = new_ip_bm_block_count
                ip_base = alloc_start + new_ip_bm_block_count
            else:
                ip_base = alloc_start
            ip_blocks = new_ip_blocks

            # Mark relocated IP (+ IP bitmap ring) blocks used in their new chunks
            for a in range(alloc_start, new_bc):
                ch_i = a // bpc
                ch = chunks[ch_i]
                if ch['bitmap'] is None:
                    ch['bitmap'] = bytearray(self.bs)
                bit_set(ch['bitmap'], a % bpc, True)
                ch['bitmap_dirty'] = True
                ch['free_count'] -= 1
                ch['xid'] = new_xid
                cibs[ch_i // self.sm_chunks_per_cib]['dirty'] = True
                sm_free_count -= 1

            # Free old IP (and old IP bitmap ring) via APFS_SFQ_MAIN at new_xid (crash-atomic!)
            fq_main_new.append((new_xid, old_ip_base, old_ip_blocks))
            if ip_bm_relocated:
                fq_main_new.append((new_xid, old_ip_bm_base, old_ip_bm_block_count))

            # Fresh IP bitmap; force every live chunk bitmap, CIB, and CAB into new_ip_base
            ipbm = bytearray(ip_bm_size * self.bs)
            for ch in chunks:
                if ch['bitmap'] is not None:
                    ch['bitmap_addr'] = 0
                    ch['bitmap_dirty'] = True
                    cibs[ch['index'] // self.sm_chunks_per_cib]['dirty'] = True
            for cib in cibs:
                cib['addr'] = 0
                cib['dirty'] = True
            for cab in cabs:
                cab['addr'] = 0
                cab['dirty'] = True

            # Update spaceman IP fields (and rebuild ring tables if IP bitmap size changed)
            if ip_bm_relocated:
                xid_off = self.sm_ip_bm_xid_off
                bm_off = xid_off + 8 * ip_bm_size
                free_next_off = bm_off + div_up(2 * ip_bm_size, 8) * 8
                sm_addr_off = div_up(free_next_off + 2 * ip_bm_block_count, 8) * 8
                entries_n = new_cabs if new_cabs > 0 else new_cibs
                sm_size = max(sm_size, div_up(sm_addr_off + 8 * entries_n, self.bs) * self.bs)
                if sm_size > SM_MAX_BLOCKS * self.bs:
                    raise ApfsGrowError(f'resized spaceman ({sm_size} B) exceeds {SM_MAX_BLOCKS} blocks')
                if len(sm) < sm_size:
                    sm.extend(b'\0' * (sm_size - len(sm)))
                sm[xid_off:] = b'\0' * (len(sm) - xid_off)
                struct.pack_into(
                    '<HHIII', sm, SM_OFF_IP_BM_FREE_HEAD,
                    ip_bm_size, ip_bm_block_count - 1, xid_off, bm_off, free_next_off
                )
                for i in range(ip_bm_size):
                    struct.pack_into('<Q', sm, xid_off + 8 * i, new_xid)
                    struct.pack_into('<H', sm, bm_off + 2 * i, i)
                for i in range(ip_bm_block_count):
                    nxt = IP_BM_INDEX_INVALID if (i < ip_bm_size or i == ip_bm_block_count - 1) else i + 1
                    struct.pack_into('<H', sm, free_next_off + 2 * i, nxt)
            struct.pack_into(
                '<QIIQQ', sm, SM_OFF_IP_BLOCK_COUNT,
                ip_blocks, ip_bm_size, ip_bm_block_count, ip_bm_base, ip_base
            )

        # Resize spaceman if CIB/CAB address array grew past current sm_size
        entries_n = new_cabs if new_cabs > 0 else new_cibs
        need_sm_bytes = sm_addr_off + 8 * entries_n
        if need_sm_bytes > sm_size:
            sm_size = div_up(need_sm_bytes, self.bs) * self.bs
            if sm_size > SM_MAX_BLOCKS * self.bs:
                raise ApfsGrowError(f'spaceman size ({sm_size} B) exceeds {SM_MAX_BLOCKS} blocks')
            sm.extend(b'\0' * (sm_size - len(sm)))

        # Collect physical writes: ordered list of (bno, bytes) written BEFORE superblock
        pre_writes = {}

        # 4. Write dirty chunk bitmaps to new IP blocks
        for ch in chunks:
            if not ch['bitmap_dirty']:
                continue
            to = self._ip_alloc_one(ipbm, ip_base, ip_blocks)
            if ch['bitmap_addr'] != 0:
                fq_ip_new.append((new_xid, ch['bitmap_addr'], 1))
            ch['bitmap_addr'] = to
            cibs[ch['index'] // self.sm_chunks_per_cib]['dirty'] = True
            pre_writes[to] = bytes(ch['bitmap'])

        # 5. Write dirty/new CIBs to new IP blocks
        for c, cib in enumerate(cibs):
            if not cib['dirty']:
                continue
            to = self._ip_alloc_one(ipbm, ip_base, ip_blocks)
            if cib['addr'] != 0:
                fq_ip_new.append((new_xid, cib['addr'], 1))
            cib['addr'] = to
            blk = bytearray(self.bs)
            struct.pack_into('<II', blk, 32, c, len(cib['chunks']))
            for i, ch in enumerate(cib['chunks']):
                struct.pack_into(
                    '<QQIIQ', blk, 40 + 32 * i,
                    ch['xid'], ch['addr'], ch['block_count'], ch['free_count'], ch['bitmap_addr']
                )
            seal(blk, to, new_xid, PHYSICAL | T_CIB)
            pre_writes[to] = bytes(blk)

        # 6. Write CABs if new_cabs > 0, and update spaceman sm_addr_offset array
        if new_cabs > 0:
            all_cib_addrs = [cib['addr'] for cib in cibs]
            new_cab_objs = []
            for k in range(new_cabs):
                slice_addrs = all_cib_addrs[k * self.sm_cibs_per_cab:(k + 1) * self.sm_cibs_per_cab]
                old_cab = cabs[k] if k < len(cabs) else None
                if old_cab is not None and not old_cab['dirty'] and old_cab['cib_addrs'] == slice_addrs:
                    new_cab_objs.append(old_cab)
                    continue
                to = self._ip_alloc_one(ipbm, ip_base, ip_blocks)
                if old_cab is not None and old_cab['addr'] != 0:
                    fq_ip_new.append((new_xid, old_cab['addr'], 1))
                blk = bytearray(self.bs)
                struct.pack_into('<II', blk, 32, k, len(slice_addrs))
                for i, ca in enumerate(slice_addrs):
                    struct.pack_into('<Q', blk, 40 + 8 * i, ca)
                seal(blk, to, new_xid, PHYSICAL | T_CAB)
                pre_writes[to] = bytes(blk)
                new_cab_objs.append({'addr': to, 'cib_addrs': slice_addrs, 'dirty': False})
            for k, cab in enumerate(new_cab_objs):
                struct.pack_into('<Q', sm, sm_addr_off + 8 * k, cab['addr'])
        else:
            for c, cib in enumerate(cibs):
                struct.pack_into('<Q', sm, sm_addr_off + 8 * c, cib['addr'])
        tail_off = sm_addr_off + 8 * entries_n
        if tail_off < len(sm):
            sm[tail_off:] = b'\0' * (len(sm) - tail_off)

        # 7. Write updated IP bitmap into the next free ring slot(s)
        if ip_bm_relocated:
            for i in range(ip_bm_size):
                pre_writes[ip_bm_base + i] = bytes(ipbm[i * self.bs:(i + 1) * self.bs])
            for i in range(ip_bm_size, ip_bm_block_count):
                pre_writes[ip_bm_base + i] = bytes(self.bs)
        else:
            free_head, free_tail, xid_off, bm_off, free_next_off = struct.unpack_from(
                '<HHIII', sm, SM_OFF_IP_BM_FREE_HEAD
            )
            for i in range(ip_bm_size):
                old_slot = struct.unpack_from('<H', sm, bm_off + 2 * i)[0]
                struct.pack_into('<H', sm, free_next_off + 2 * free_tail, old_slot)
                free_tail = old_slot
                struct.pack_into('<H', sm, free_next_off + 2 * old_slot, IP_BM_INDEX_INVALID)
                fresh = free_head
                if fresh >= ip_bm_block_count or fresh == IP_BM_INDEX_INVALID:
                    raise ApfsGrowError('IP bitmap free ring exhausted')
                free_head = struct.unpack_from('<H', sm, free_next_off + 2 * fresh)[0]
                struct.pack_into('<H', sm, free_next_off + 2 * fresh, IP_BM_INDEX_INVALID)
                struct.pack_into('<H', sm, bm_off + 2 * i, fresh)
                struct.pack_into('<Q', sm, xid_off + 8 * i, new_xid)
                pre_writes[ip_bm_base + fresh] = bytes(ipbm[i * self.bs:(i + 1) * self.bs])
            struct.pack_into('<HH', sm, SM_OFF_IP_BM_FREE_HEAD, free_head, free_tail)

        # 8. Update spaceman device counts & free-queue node limits
        struct.pack_into(
            '<QQIIQI', sm, SM_OFF_DEV_MAIN,
            new_bc, new_chunks, new_cibs, new_cabs, sm_free_count, sm_addr_off
        )
        ip_limit = max(self.fq_meta[0]['limit'], ip_fq_node_limit(new_chunks))
        main_limit = max(self.fq_meta[1]['limit'], main_fq_node_limit(new_bc))

        # 9. Build ephemeral objects: free queues, reaper, spaceman, any extra ephemerals
        ephs = []
        for q, (fq_list, lim, off) in enumerate((
            (fq_ip_new, ip_limit, SM_OFF_FQ_IP),
            (fq_main_new, main_limit, SM_OFF_FQ_MAIN),
        )):
            tree_oid = self.fq_meta[q]['tree_oid']
            if tree_oid != 0:
                q_ephs, q_cnt, q_oldest = self._build_fq_tree(tree_oid, fq_list, lim, next_oid_box, new_xid)
                ephs.extend(q_ephs)
                struct.pack_into('<QQQH', sm, off, q_cnt, tree_oid, q_oldest, lim)

        reaper = bytearray(self.reaper)
        seal(reaper, self.reaper_oid, new_xid, EPHEMERAL | T_REAPER)
        ephs.append((self.reaper_oid, EPHEMERAL | T_REAPER, 0, bytes(reaper)))

        seal(sm, self.sm_oid, new_xid, EPHEMERAL | T_SPACEMAN)
        ephs.append((self.sm_oid, EPHEMERAL | T_SPACEMAN, 0, bytes(sm)))

        for ent, raw in self.extra_ephs:
            buf = bytearray(raw)
            seal(buf, ent['oid'], new_xid, ent['type'], ent['subtype'])
            ephs.append((ent['oid'], ent['type'], ent['subtype'], bytes(buf)))

        # 10. Place ephemeral objects in checkpoint data ring & build checkpoint map(s)
        per_cpm = (self.bs - 40) // 40
        need_data = sum(len(d) // self.bs for _o, _t, _st, d in ephs)
        need_cpm_blks = div_up(len(ephs), per_cpm)
        if need_data * 2 + self.xp_data_len > self.xp_data_blocks:
            raise ApfsGrowError('checkpoint data ring too small for commit')
        if need_cpm_blks + 1 + self.xp_desc_len > self.xp_desc_blocks:
            raise ApfsGrowError('checkpoint descriptor ring too small for commit')

        at = self.xp_data_next
        data_first = at
        data_used = 0
        desc_at = self.xp_desc_next
        desc_first = desc_at
        cpm_blocks_written = 0
        cpm_blk = bytearray(self.bs)
        m = 0

        for oid, otype, subtype, data in ephs:
            nb = len(data) // self.bs
            if m == per_cpm:
                struct.pack_into('<II', cpm_blk, 32, 0, m)
                cpm_bno = self.xp_desc_base + desc_at
                seal(cpm_blk, cpm_bno, new_xid, PHYSICAL | T_CPMAP)
                pre_writes[cpm_bno] = bytes(cpm_blk)
                desc_at = (desc_at + 1) % self.xp_desc_blocks
                cpm_blocks_written += 1
                cpm_blk = bytearray(self.bs)
                m = 0
            if at + nb > self.xp_data_blocks:
                data_used += self.xp_data_blocks - at
                at = 0
            paddr = self.xp_data_base + at
            for k in range(nb):
                pre_writes[paddr + k] = data[k * self.bs:(k + 1) * self.bs]
            struct.pack_into('<IIIIQQQ', cpm_blk, 40 + 40 * m, otype, subtype, len(data), 0, 0, oid, paddr)
            m += 1
            at += nb
            data_used += nb

        struct.pack_into('<II', cpm_blk, 32, APFS_CHECKPOINT_MAP_LAST, m)
        cpm_bno = self.xp_desc_base + desc_at
        seal(cpm_blk, cpm_bno, new_xid, PHYSICAL | T_CPMAP)
        pre_writes[cpm_bno] = bytes(cpm_blk)
        cpm_blocks_written += 1
        desc_at = (desc_at + 1) % self.xp_desc_blocks

        # 11. Build new live NX superblock (written LAST for crash atomicity)
        new_nx = bytearray(self.live_nx)
        struct.pack_into('<Q', new_nx, NX_OFF_BLOCK_COUNT, new_bc)
        struct.pack_into('<QQ', new_nx, NX_OFF_NEXT_OID, next_oid_box[0], new_xid + 1)
        new_desc_next = (desc_at + 1) % self.xp_desc_blocks
        new_data_next = at % self.xp_data_blocks
        struct.pack_into(
            '<IIIIII', new_nx, NX_OFF_XP_DESC_NEXT,
            new_desc_next, new_data_next, desc_first, cpm_blocks_written + 1, data_first, data_used
        )
        new_max_fs = max(self.max_fs, min(100, div_up(new_bc * self.bs, 512 * 1024 * 1024)))
        struct.pack_into('<I', new_nx, NX_OFF_MAX_FS, new_max_fs)
        seal(new_nx, OID_NX, new_xid, EPHEMERAL | T_NX)
        new_nx_bno = self.xp_desc_base + desc_at

        return {
            'noop': False,
            'need_extend': need_extend,
            'old_file_size': self.dev_size,
            'new_file_size': target_bytes if need_extend else self.dev_size,
            'old_xid': self.live_xid,
            'new_xid': new_xid,
            'old_blocks': old_bc,
            'new_blocks': new_bc,
            'added_blocks': new_bc - old_bc,
            'old_chunks': self.sm_chunk_count,
            'new_chunks': new_chunks,
            'old_cibs': self.sm_cib_count,
            'new_cibs': new_cibs,
            'old_cabs': self.sm_cab_count,
            'new_cabs': new_cabs,
            'old_free_blocks': self.sm_free_count,
            'new_free_blocks': sm_free_count,
            'ip_relocated': ip_relocated,
            'ip_bm_relocated': ip_bm_relocated,
            'new_ip_base': ip_base,
            'new_ip_blocks': ip_blocks,
            'new_nx_bno': new_nx_bno,
            'pre_writes': pre_writes,
            'new_nx': bytes(new_nx),
        }

    def save_backup(self, backup_path, plan):
        """Save verified pre-grow metadata backup covering block 0, desc ring, and all modified blocks."""
        bnos = {0, plan['new_nx_bno']}
        for i in range(self.xp_desc_blocks):
            bnos.add(self.xp_desc_base + i)
        for bno in plan['pre_writes']:
            if bno < self.block_count:
                bnos.add(bno)

        blocks_map = {}
        manifest_hasher = hashlib.sha256()
        for bno in sorted(bnos):
            raw = self.read_block(bno)
            h = hashlib.sha256(raw).hexdigest()
            z = base64.b64encode(zlib.compress(raw, 6)).decode('ascii')
            blocks_map[str(bno)] = {'sha256': h, 'zlib_b64': z}
            manifest_hasher.update(f'{bno}:{h}\n'.encode('ascii'))

        payload = {
            'format': 'apfs-grow-backup-v1',
            'container_uuid': self.nx_uuid.hex(),
            'block_size': self.bs,
            'original_file_size': self.dev_size,
            'file_extended': bool(plan['need_extend']),
            'original_block_count': self.block_count,
            'original_xid': self.live_xid,
            'target_block_count': plan['new_blocks'],
            'manifest_sha256': manifest_hasher.hexdigest(),
            'blocks': blocks_map,
        }
        encoded = json.dumps(payload, sort_keys=True, separators=(',', ':')).encode('utf-8')
        tmp = backup_path + '.tmp'
        with open(tmp, 'wb') as f:
            f.write(encoded)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, backup_path)

        # Read back and verify backup integrity before touching the container
        verify_backup_file(backup_path)
        return len(blocks_map)

    def apply_plan(self, plan):
        """Execute a planned grow transaction with fsync barriers for crash atomicity."""
        if not self.writable:
            raise ApfsGrowError('container not opened writable')
        if plan.get('noop'):
            return
        if plan['need_extend']:
            os.ftruncate(self.fd, plan['new_file_size'])
            os.fsync(self.fd)
            self.dev_size = plan['new_file_size']
        # 1. Write all non-superblock blocks (bitmaps, CIBs, CABs, IP bitmap, ephemerals, CPMs)
        for bno in sorted(plan['pre_writes']):
            pwrite_exact(self.fd, bno * self.bs, plan['pre_writes'][bno])
        os.fsync(self.fd)
        # 2. Commit live checkpoint superblock into descriptor ring
        pwrite_exact(self.fd, plan['new_nx_bno'] * self.bs, plan['new_nx'])
        os.fsync(self.fd)
        # 3. Update block 0 copy
        pwrite_exact(self.fd, 0, plan['new_nx'])
        os.fsync(self.fd)


def verify_backup_file(backup_path):
    """Load and cryptographically verify a backup file created by save_backup()."""
    with open(backup_path, 'rb') as f:
        payload = json.loads(f.read().decode('utf-8'))
    if payload.get('format') != 'apfs-grow-backup-v1':
        raise ApfsGrowError(f"unsupported backup format: {payload.get('format')!r}")
    bs = payload['block_size']
    blocks = payload['blocks']
    hasher = hashlib.sha256()
    decoded = {}
    for k in sorted(blocks.keys(), key=int):
        ent = blocks[k]
        raw = zlib.decompress(base64.b64decode(ent['zlib_b64']))
        if len(raw) != bs:
            raise ApfsGrowError(f'backup block {k} has length {len(raw)} != {bs}')
        h = hashlib.sha256(raw).hexdigest()
        if h != ent['sha256']:
            raise ApfsGrowError(f'backup block {k} SHA-256 mismatch')
        hasher.update(f'{k}:{h}\n'.encode('ascii'))
        decoded[int(k)] = raw
    if hasher.hexdigest() != payload['manifest_sha256']:
        raise ApfsGrowError('backup manifest_sha256 mismatch')
    return payload, decoded


def restore_backup(image_path, backup_path):
    """Restore a verified metadata backup back onto image_path."""
    payload, decoded = verify_backup_file(backup_path)
    bs = payload['block_size']
    fd = os.open(image_path, os.O_RDWR)
    try:
        st = os.fstat(fd)
        blk0 = pread_exact(fd, 0, bs)
        cur_uuid = blk0[NX_OFF_UUID:NX_OFF_UUID + 16].hex()
        if cur_uuid != payload['container_uuid']:
            raise ApfsGrowError(
                f"UUID mismatch: image has {cur_uuid}, backup is for {payload['container_uuid']}"
            )
        # Write all non-block-0 blocks first, then block 0 last
        for bno in sorted(decoded):
            if bno != 0:
                pwrite_exact(fd, bno * bs, decoded[bno])
        os.fsync(fd)
        if 0 in decoded:
            pwrite_exact(fd, 0, decoded[0])
            os.fsync(fd)
        if payload.get('file_extended') and stat.S_ISREG(st.st_mode):
            orig_sz = payload['original_file_size']
            if device_size_of(fd) > orig_sz:
                os.ftruncate(fd, orig_sz)
                os.fsync(fd)
    finally:
        os.close(fd)
    with ApfsContainer(image_path, writable=False) as c:
        c.load_and_verify()
        return c.summary()


def format_plan_text(summary, plan):
    if plan.get('noop'):
        return (
            f"apfs-grow: {summary['path']} already at {plan['new_blocks']} blocks "
            f"({plan['new_blocks'] * summary['block_size']} B); no changes needed"
        )
    bs = summary['block_size']
    lines = [
        f"apfs-grow: {summary['path']} (uuid={summary['uuid']})",
        f"  xid:       {plan['old_xid']} -> {plan['new_xid']} (nx bno {plan['new_nx_bno']})",
        f"  blocks:    {plan['old_blocks']} -> {plan['new_blocks']} "
        f"(+{plan['added_blocks']} blocks / +{plan['added_blocks'] * bs / (1024 ** 2):.2f} MiB)",
        f"  size:      {plan['old_blocks'] * bs / (1024 ** 3):.3f} GiB -> "
        f"{plan['new_blocks'] * bs / (1024 ** 3):.3f} GiB",
        f"  free:      {plan['old_free_blocks']} -> {plan['new_free_blocks']} blocks "
        f"({plan['new_free_blocks'] * bs / (1024 ** 3):.3f} GiB)",
        f"  chunks:    {plan['old_chunks']} -> {plan['new_chunks']} "
        f"(CIBs {plan['old_cibs']} -> {plan['new_cibs']}, CABs {plan['old_cabs']} -> {plan['new_cabs']})",
        f"  writes:    {len(plan['pre_writes'])} pre-commit blocks + live NXSB + block 0"
        + (f" (extend file -> {plan['new_file_size']} B)" if plan['need_extend'] else ''),
    ]
    if plan['ip_relocated']:
        lines.append(
            f"  ip-reloc:  new ip_base={plan['new_ip_base']} ({plan['new_ip_blocks']} blocks)"
            + (' + ip_bm relocated' if plan['ip_bm_relocated'] else '')
        )
    return '\n'.join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('image', help='APFS container image file or block device')
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument('--check', action='store_true', help='verify container checksums and spaceman invariants')
    mode.add_argument('--target-bytes', help='grow container to exact size (e.g. 45GiB, 48318382080)')
    mode.add_argument('--target-blocks', type=int, help='grow container to exact block count')
    mode.add_argument('--grow-to-file', action='store_true', help='grow container to fit file/device size')
    mode.add_argument('--restore', metavar='BACKUP', help='restore metadata backup created by --backup')
    ap.add_argument('--reserve-bytes', default='0', help='with --grow-to-file: leave N bytes unused at end (e.g. 1GiB)')
    ap.add_argument('--extend-file', action='store_true', help='extend regular image file via ftruncate if smaller')
    ap.add_argument('--dry-run', action='store_true', help='validate and print plan without modifying image')
    ap.add_argument('--backup', metavar='PATH', help='save verified pre-grow metadata backup before writing')
    ap.add_argument('--allow-cab', action='store_true', help='allow CAB (cib-address block) layout')
    ap.add_argument('--relocate-ip', action='store_true', help='relocate internal pool if existing IP is too small')
    ap.add_argument('--json', action='store_true', help='output JSON summary')
    args = ap.parse_args(argv)

    try:
        if args.restore:
            summary = restore_backup(args.image, args.restore)
            if args.json:
                print(json.dumps({'restored': True, 'summary': summary}, indent=2))
            else:
                print(
                    f"apfs-grow: restored {args.image} from {args.restore}: "
                    f"xid={summary['xid']} blocks={summary['block_count']} free={summary['free_blocks']} [OK]"
                )
            return 0

        writable = (not args.check) and (not args.dry_run)
        with ApfsContainer(args.image, writable=writable) as c:
            c.load_and_verify()
            before = c.summary()

            if args.check:
                if args.json:
                    print(json.dumps(before, indent=2))
                else:
                    print(
                        f"apfs-grow: check OK: {args.image} uuid={before['uuid']} xid={before['xid']} "
                        f"blocks={before['block_count']} ({before['container_bytes'] / (1024 ** 3):.3f} GiB) "
                        f"free={before['free_blocks']} ({before['free_bytes'] / (1024 ** 3):.3f} GiB) "
                        f"chunks={before['chunks']} cibs={before['cibs']} cabs={before['cabs']}"
                    )
                    for w in before['warnings']:
                        print(f'  warning: {w}')
                return 0

            if args.target_blocks is not None:
                target_blocks = args.target_blocks
            elif args.target_bytes is not None:
                tb = parse_size(args.target_bytes)
                if tb % c.bs != 0:
                    raise ApfsGrowError(
                        f'--target-bytes ({tb}) must be a multiple of container block size ({c.bs})'
                    )
                target_blocks = tb // c.bs
            else:
                reserve = parse_size(args.reserve_bytes)
                if reserve >= c.dev_size:
                    raise ApfsGrowError(f'--reserve-bytes ({reserve}) >= file/device size ({c.dev_size})')
                target_blocks = (c.dev_size - reserve) // c.bs

            plan = c.plan_grow(
                target_blocks,
                extend_file=args.extend_file,
                allow_cab=args.allow_cab,
                relocate_ip=args.relocate_ip,
            )

            if args.dry_run or plan.get('noop'):
                out = {k: v for k, v in plan.items() if k not in ('pre_writes', 'new_nx')}
                out['pre_write_count'] = len(plan.get('pre_writes', {}))
                out['dry_run'] = bool(args.dry_run)
                if args.json:
                    print(json.dumps(out, indent=2))
                else:
                    prefix = '[dry-run] ' if args.dry_run else ''
                    print(prefix + format_plan_text(before, plan))
                return 0

            backup_blocks = None
            if args.backup:
                backup_blocks = c.save_backup(args.backup, plan)

            c.apply_plan(plan)

        # Post-grow full verification on freshly re-opened image
        with ApfsContainer(args.image, writable=False) as c2:
            c2.load_and_verify()
            after = c2.summary()
            if after['block_count'] != plan['new_blocks'] or after['xid'] != plan['new_xid']:
                raise ApfsGrowError('post-grow verification saw unexpected block_count/xid')

        out = {k: v for k, v in plan.items() if k not in ('pre_writes', 'new_nx')}
        out['pre_write_count'] = len(plan['pre_writes'])
        out['backup_blocks'] = backup_blocks
        out['verified'] = True
        if args.json:
            print(json.dumps(out, indent=2))
        else:
            print(format_plan_text(before, plan))
            if backup_blocks is not None:
                print(f'  backup:    {args.backup} ({backup_blocks} blocks verified)')
            print('  verify:    post-grow full Fletcher-64 + spaceman check OK')
        return 0
    except (ApfsGrowError, OSError, ValueError) as exc:
        print(f'apfs-grow: error: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
