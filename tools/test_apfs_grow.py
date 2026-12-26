#!/usr/bin/env python3
"""Unit and integration tests for tools/apfs-grow.py (FS-07 Step 4).

Builds synthetic APFS images via tools/mkapfs.py, grows them across same-chunk,
multi-chunk, CIB-boundary (Pixel 5 36 GiB -> 45 GiB -> 50 GiB sparse geometry),
and IP-relocation cases, verifies Fletcher-64 checksums and file contents via
an independent APFS B-tree reader, tests dry-run/backup/restore/idempotency/errors,
and exercises the actual XNU kernel writer (xnu/src/bsd/miscfs/apfs/apfs_w.c).
"""
import hashlib
import importlib.util
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
APFS_GROW = HERE / 'apfs-grow.py'
MKAPFS = HERE / 'mkapfs.py'
APFS_SRC = REPO / 'xnu' / 'src' / 'bsd' / 'miscfs' / 'apfs'


def _load_grow():
    spec = importlib.util.spec_from_file_location('apfs_grow_mod', str(APFS_GROW))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


GROW = _load_grow()


# ------------------------------------------------------------------ independent Python APFS reader

class MiniApfsReader:
    """Minimal read-only APFS container/volume/file reader for test verification."""

    def __init__(self, path):
        self.path = str(path)
        self.fd = os.open(self.path, os.O_RDONLY)
        blk0 = os.pread(self.fd, 4096, 0)
        assert blk0[32:36] == b'NXSB', 'bad NXSB magic'
        self.bs = struct.unpack_from('<I', blk0, 36)[0]
        if self.bs != 4096:
            blk0 = os.pread(self.fd, self.bs, 0)
        assert GROW.checksum_ok(blk0), 'block 0 bad checksum'
        desc_blocks = struct.unpack_from('<I', blk0, 104)[0]
        desc_base = struct.unpack_from('<Q', blk0, 112)[0]
        best = None
        best_xid = 0
        for i in range(desc_blocks):
            b = self.read_blk(desc_base + i)
            if not GROW.checksum_ok(b):
                continue
            oid, xid, otype, _ = struct.unpack_from('<QQII', b, 8)
            if (otype & 0xffff) == 1 and oid == 1 and b[32:36] == b'NXSB' and xid > best_xid:
                best_xid = xid
                best = b
        assert best is not None, 'no live NXSB'
        self.nx = best
        self.xid = best_xid
        self.block_count = struct.unpack_from('<Q', best, 40)[0]
        self.omap_bno = struct.unpack_from('<Q', best, 160)[0]
        self.fs_oids = [
            struct.unpack_from('<Q', best, 184 + 8 * i)[0]
            for i in range(struct.unpack_from('<I', best, 180)[0])
        ]
        self.fs_oids = [o for o in self.fs_oids if o != 0]

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def read_blk(self, bno):
        return os.pread(self.fd, self.bs, bno * self.bs)

    def _btree_iter(self, root_bno, omap=None):
        def walk(ref):
            paddr = omap[ref] if omap is not None else ref
            blk = self.read_blk(paddr)
            assert GROW.checksum_ok(blk), f'btree block {paddr} bad checksum'
            flags, level, nkeys = struct.unpack_from('<HHI', blk, 32)
            toc_off, toc_len = struct.unpack_from('<HH', blk, 40)
            key_base = 56 + toc_off + toc_len
            val_end = self.bs - (40 if (flags & 1) else 0)
            fixed = bool(flags & 4)
            for i in range(nkeys):
                if fixed:
                    koff, voff = struct.unpack_from('<HH', blk, 56 + toc_off + 4 * i)
                    k = blk[key_base + koff:key_base + koff + 16]
                    v = b'' if voff == 0xffff else blk[val_end - voff:val_end - voff + (8 if level > 0 else 16)]
                else:
                    koff, klen, voff, vlen = struct.unpack_from('<HHHH', blk, 56 + toc_off + 8 * i)
                    k = blk[key_base + koff:key_base + koff + klen]
                    v = b'' if voff == 0xffff else blk[val_end - voff:val_end - voff + vlen]
                if level > 0:
                    child = struct.unpack_from('<Q', v, 0)[0]
                    yield from walk(child)
                else:
                    yield k, v

        yield from walk(root_bno)

    def _load_omap(self, omap_bno):
        om = self.read_blk(omap_bno)
        assert GROW.checksum_ok(om), f'omap {omap_bno} bad checksum'
        tree_bno = struct.unpack_from('<Q', om, 48)[0]
        mapping = {}
        for k, v in self._btree_iter(tree_bno):
            oid, _xid = struct.unpack_from('<QQ', k, 0)
            _fl, _sz, paddr = struct.unpack_from('<IIQ', v, 0)
            mapping[oid] = paddr
        return mapping

    def read_volume_files(self, vol_index=0):
        nx_omap = self._load_omap(self.omap_bno)
        vsb = self.read_blk(nx_omap[self.fs_oids[vol_index]])
        assert GROW.checksum_ok(vsb) and vsb[32:36] == b'APSB'
        vol_omap_bno, root_tree_oid = struct.unpack_from('<QQ', vsb, 0x80)
        vol_omap = self._load_omap(vol_omap_bno)

        inodes = {}
        dirents = {}
        extents = {}
        symlinks = {}
        xattrs = {}
        for k, v in self._btree_iter(root_tree_oid, omap=vol_omap):
            raw = struct.unpack_from('<Q', k, 0)[0]
            oid = raw & 0x0fffffffffffffff
            jtype = raw >> 60
            if jtype == 3:  # J_INODE
                mode = struct.unpack_from('<H', v, 80)[0]
                inodes[oid] = {'mode': mode, 'val': v}
            elif jtype == 9:  # J_DIR_REC
                nlen = struct.unpack_from('<I', k, 8)[0] & 0x3ff
                name = k[12:12 + nlen].rstrip(b'\0').decode('utf-8')
                child_oid, _dt, dtype = struct.unpack_from('<QQH', v, 0)
                dirents.setdefault(oid, {})[name] = (child_oid, dtype & 0xf)
            elif jtype == 8:  # J_FILE_EXTENT
                laddr = struct.unpack_from('<Q', k, 8)[0]
                len_fl, paddr, _cid = struct.unpack_from('<QQQ', v, 0)
                extents.setdefault(oid, []).append((laddr, len_fl & 0x00ffffffffffffff, paddr))
            elif jtype == 4:  # J_XATTR
                nlen = struct.unpack_from('<H', k, 8)[0]
                xname = k[10:10 + nlen].rstrip(b'\0').decode('utf-8')
                xfl, xlen = struct.unpack_from('<HH', v, 0)
                xdata = v[4:4 + xlen]
                if xname == 'com.apple.fs.symlink':
                    symlinks[oid] = xdata.rstrip(b'\0').decode('utf-8')
                else:
                    xattrs.setdefault(oid, {})[xname] = (xfl, xdata)

        def inode_size(val):
            # Parse xfields to find INO_EXT_TYPE_DSTREAM (type 8)
            if len(val) <= 92:
                return 0
            num_exts, _used = struct.unpack_from('<HH', val, 92)
            off = 96
            descs = []
            for _ in range(num_exts):
                xt, xf, xl = struct.unpack_from('<BBH', val, off)
                descs.append((xt, xf, xl))
                off += 4
            for xt, _xf, xl in descs:
                if xt == 8:  # INO_EXT_TYPE_DSTREAM
                    return struct.unpack_from('<Q', val, off)[0]
                off += ((xl + 7) // 8) * 8
            return 0

        files = {}
        links = {}

        def walk_dir(dir_oid, prefix):
            for name, (child_oid, dtype) in sorted(dirents.get(dir_oid, {}).items()):
                rel = f'{prefix}{name}'
                if dtype == 4:
                    walk_dir(child_oid, rel + '/')
                elif dtype == 10:
                    links[rel] = symlinks[child_oid]
                elif dtype == 8:
                    sz = inode_size(inodes[child_oid]['val'])
                    buf = bytearray(sz)
                    for laddr, elen, paddr in sorted(extents.get(child_oid, [])):
                        raw = os.pread(self.fd, elen, paddr * self.bs)
                        end = min(sz, laddr + elen)
                        if laddr < end:
                            buf[laddr:end] = raw[:end - laddr]
                    files[rel] = bytes(buf)

        walk_dir(2, '')
        return files, links


def _make_sample_tree(root_dir):
    root = Path(root_dir)
    (root / 'sub' / 'deep').mkdir(parents=True)
    payloads = {
        'hello.txt': b'hello apfs grow world!\n',
        'empty.bin': b'',
        'sub/multi_block.bin': bytes((i * 37 + 11) & 0xff for i in range(4096 * 3 + 123)),
        'sub/deep/config.json': b'{"fs07": true, "step": 4}\n',
    }
    for rel, data in payloads.items():
        (root / rel).write_bytes(data)
    os.symlink('hello.txt', root / 'link_hello')
    os.link(root / 'hello.txt', root / 'hard_hello.txt')
    payloads['hard_hello.txt'] = payloads['hello.txt']
    return payloads, {'link_hello': 'hello.txt'}


def _build_apfs(src_dir, out_img, blocks):
    r = subprocess.run(
        [sys.executable, str(MKAPFS), '-o', str(out_img), '--hardlinks', '--blocks', str(blocks), f'Root={src_dir}'],
        capture_output=True, text=True,
    )
    assert r.returncode == 0, f'mkapfs failed: {r.stderr}\n{r.stdout}'


def _run_grow(*args):
    return subprocess.run(
        [sys.executable, str(APFS_GROW), *map(str, args)],
        capture_output=True, text=True,
    )


class ApfsGrowTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='apfs_grow_test_')
        self.src = Path(self.tmp.name) / 'src'
        self.src.mkdir()
        self.expected_files, self.expected_links = _make_sample_tree(self.src)

    def tearDown(self):
        self.tmp.cleanup()

    def _assert_files_intact(self, img):
        with MiniApfsReader(img) as rd:
            files, links = rd.read_volume_files(0)
        self.assertEqual(files, self.expected_files)
        self.assertEqual(links, self.expected_links)

    def test_grow_within_same_chunk_and_verify_files(self):
        img = Path(self.tmp.name) / 'same_chunk.img'
        _build_apfs(self.src, img, blocks=2048)

        r0 = _run_grow(img, '--check', '--json')
        self.assertEqual(r0.returncode, 0, r0.stderr)
        before = json.loads(r0.stdout)
        self.assertEqual(before['block_count'], 2048)
        self.assertEqual(before['chunks'], 1)
        self.assertEqual(before['xid'], 1)

        r1 = _run_grow(img, '--target-bytes', '16MiB', '--extend-file', '--json')
        self.assertEqual(r1.returncode, 0, r1.stderr)
        res = json.loads(r1.stdout)
        self.assertEqual(res['old_blocks'], 2048)
        self.assertEqual(res['new_blocks'], 4096)
        self.assertEqual(res['added_blocks'], 2048)
        self.assertEqual(res['new_xid'], 2)
        self.assertEqual(res['new_free_blocks'], before['free_blocks'] + 2048)
        self.assertEqual(img.stat().st_size, 4096 * 4096)

        r2 = _run_grow(img, '--check', '--json')
        self.assertEqual(r2.returncode, 0, r2.stderr)
        after = json.loads(r2.stdout)
        self.assertEqual(after['block_count'], 4096)
        self.assertEqual(after['free_blocks'], before['free_blocks'] + 2048)
        self.assertEqual(after['xid'], 2)
        self._assert_files_intact(img)

    def test_grow_across_chunks_with_grow_to_file_and_reserve(self):
        img = Path(self.tmp.name) / 'multi_chunk.img'
        # 300 MiB = 76800 blocks (2 full chunks + 1 partial chunk of 11264 blocks; IP = 12 blocks)
        _build_apfs(self.src, img, blocks=76800)
        before = json.loads(_run_grow(img, '--check', '--json').stdout)
        self.assertEqual(before['chunks'], 3)

        # Simulate partition larger than container: 600 MiB file, leave 64 MiB reserved -> 536 MiB = 137216 blocks (5 chunks)
        os.truncate(img, 600 * 1024 * 1024)
        r = _run_grow(img, '--grow-to-file', '--reserve-bytes', '64MiB', '--json')
        self.assertEqual(r.returncode, 0, r.stderr)
        res = json.loads(r.stdout)
        expected_blocks = (600 - 64) * 1024 * 1024 // 4096
        self.assertEqual(res['new_blocks'], expected_blocks)
        self.assertEqual(res['new_chunks'], 5)
        self.assertEqual(res['new_cibs'], 1)
        self.assertEqual(res['new_cabs'], 0)
        self.assertEqual(res['new_free_blocks'], before['free_blocks'] + (expected_blocks - 76800))
        self.assertFalse(res['ip_relocated'])

        after = json.loads(_run_grow(img, '--check', '--json').stdout)
        self.assertEqual(after['block_count'], expected_blocks)
        self.assertEqual(after['chunks'], 5)
        self._assert_files_intact(img)

    def test_pixel5_geometry_36gib_to_45gib_to_50gib_cib_boundary(self):
        img = Path(self.tmp.name) / 'pixel5_sparse.img'
        # Exact Pixel 5 ios27 container geometry: 36 GiB = 9,437,184 blocks (288 chunks, 3 CIBs, IP = 873 blocks)
        bc_36g = 36 * 1024 * 1024 * 1024 // 4096
        _build_apfs(self.src, img, blocks=bc_36g)
        s0 = json.loads(_run_grow(img, '--check', '--json').stdout)
        self.assertEqual(s0['chunks'], 288)
        self.assertEqual(s0['cibs'], 3)
        self.assertEqual(s0['cabs'], 0)

        # Step 4 target: 46191 MiB partition minus 1 GiB reserve = 45167 MiB (353 chunks, still 3 CIBs)
        os.truncate(img, 46191 * 1024 * 1024)
        r1 = _run_grow(img, '--grow-to-file', '--reserve-bytes', '1GiB', '--json')
        self.assertEqual(r1.returncode, 0, r1.stderr)
        res1 = json.loads(r1.stdout)
        bc_45g = (46191 - 1024) * 1024 * 1024 // 4096
        self.assertEqual(res1['new_blocks'], bc_45g)
        self.assertEqual(res1['new_chunks'], 353)
        self.assertEqual(res1['new_cibs'], 3)
        self.assertEqual(res1['new_cabs'], 0)
        self.assertFalse(res1['ip_relocated'])
        self.assertEqual(res1['new_free_blocks'], s0['free_blocks'] + (bc_45g - bc_36g))

        # Second grow past 3*126 = 378 chunks -> 50 GiB = 400 chunks -> 4 CIBs (crosses CIB boundary!)
        r2 = _run_grow(img, '--target-bytes', '50GiB', '--extend-file', '--json')
        self.assertEqual(r2.returncode, 0, r2.stderr)
        res2 = json.loads(r2.stdout)
        bc_50g = 50 * 1024 * 1024 * 1024 // 4096
        self.assertEqual(res2['new_blocks'], bc_50g)
        self.assertEqual(res2['new_chunks'], 400)
        self.assertEqual(res2['old_cibs'], 3)
        self.assertEqual(res2['new_cibs'], 4)
        self.assertEqual(res2['new_cabs'], 0)
        self.assertFalse(res2['ip_relocated'])
        self.assertEqual(res2['new_xid'], 3)

        s2 = json.loads(_run_grow(img, '--check', '--json').stdout)
        self.assertEqual(s2['cibs'], 4)
        self.assertEqual(s2['chunks'], 400)
        self.assertEqual(s2['free_blocks'], s0['free_blocks'] + (bc_50g - bc_36g))
        self._assert_files_intact(img)

    def test_relocate_ip_when_existing_ip_too_small(self):
        img = Path(self.tmp.name) / 'tiny_to_1g.img'
        _build_apfs(self.src, img, blocks=2048)  # 8 MiB, 1 chunk, ip_blocks = 6

        # Without --relocate-ip: refused cleanly
        r_fail = _run_grow(img, '--target-bytes', '1GiB', '--extend-file')
        self.assertNotEqual(r_fail.returncode, 0)
        self.assertIn('--relocate-ip', r_fail.stderr)
        self.assertEqual(img.stat().st_size, 2048 * 4096)

        # With --relocate-ip: succeeds and passes full check
        r_ok = _run_grow(img, '--target-bytes', '1GiB', '--extend-file', '--relocate-ip', '--json')
        self.assertEqual(r_ok.returncode, 0, r_ok.stderr)
        res = json.loads(r_ok.stdout)
        self.assertTrue(res['ip_relocated'])
        self.assertEqual(res['new_chunks'], 8)
        self.assertGreaterEqual(res['new_ip_blocks'], (8 + 1) * 3)

        chk = json.loads(_run_grow(img, '--check', '--json').stdout)
        self.assertEqual(chk['block_count'], 262144)
        self.assertEqual(chk['fq_main_blocks'], 6)  # old IP queued in APFS_SFQ_MAIN for atomic reclaim
        self._assert_files_intact(img)

    def test_dry_run_idempotency_backup_and_restore(self):
        img = Path(self.tmp.name) / 'backup_test.img'
        bak = Path(self.tmp.name) / 'meta.bak.json'
        _build_apfs(self.src, img, blocks=2048)
        orig_sha = hashlib.sha256(img.read_bytes()).hexdigest()

        # Dry run must not modify a single byte
        rd = _run_grow(img, '--target-blocks', '4096', '--extend-file', '--dry-run', '--json')
        self.assertEqual(rd.returncode, 0, rd.stderr)
        self.assertTrue(json.loads(rd.stdout)['dry_run'])
        self.assertEqual(hashlib.sha256(img.read_bytes()).hexdigest(), orig_sha)

        # Idempotent no-op when target == current
        rn = _run_grow(img, '--target-blocks', '2048', '--json')
        self.assertEqual(rn.returncode, 0, rn.stderr)
        self.assertTrue(json.loads(rn.stdout)['noop'])
        self.assertEqual(hashlib.sha256(img.read_bytes()).hexdigest(), orig_sha)

        # Grow with backup
        rg = _run_grow(img, '--target-blocks', '4096', '--extend-file', '--backup', bak, '--json')
        self.assertEqual(rg.returncode, 0, rg.stderr)
        self.assertTrue(bak.is_file())
        self.assertEqual(img.stat().st_size, 4096 * 4096)

        # Corrupted backup must be rejected
        bad_bak = Path(self.tmp.name) / 'bad.bak.json'
        raw_bak = json.loads(bak.read_text(encoding='utf-8'))
        raw_bak['manifest_sha256'] = '0' * 64
        bad_bak.write_text(json.dumps(raw_bak), encoding='utf-8')
        rbad = _run_grow(img, '--restore', bad_bak)
        self.assertNotEqual(rbad.returncode, 0)
        self.assertIn('manifest_sha256', rbad.stderr)

        # Valid restore rolls back cleanly to exact pre-grow image
        rr = _run_grow(img, '--restore', bak, '--json')
        self.assertEqual(rr.returncode, 0, rr.stderr)
        restored = json.loads(rr.stdout)['summary']
        self.assertEqual(restored['block_count'], 2048)
        self.assertEqual(restored['xid'], 1)
        self.assertEqual(img.stat().st_size, 2048 * 4096)
        self.assertEqual(hashlib.sha256(img.read_bytes()).hexdigest(), orig_sha)
        self._assert_files_intact(img)

    def test_error_handling(self):
        img = Path(self.tmp.name) / 'errors.img'
        _build_apfs(self.src, img, blocks=2048)

        # Shrink refused
        r = _run_grow(img, '--target-blocks', '1024')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('shrinking', r.stderr)

        # Target past file size without --extend-file refused
        r = _run_grow(img, '--target-blocks', '4096')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('--extend-file', r.stderr)

        # Non-block-aligned --target-bytes refused
        r = _run_grow(img, '--target-bytes', '8388609', '--extend-file')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('multiple of container block size', r.stderr)

        # CAB threshold (>507 CIBs = >63882 chunks) refused without --allow-cab
        r = _run_grow(img, '--target-blocks', str(63883 * 32768), '--extend-file', '--dry-run')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('--allow-cab', r.stderr)

        # Corrupt block 0 checksum detected by --check
        corrupt = Path(self.tmp.name) / 'corrupt.img'
        shutil.copyfile(img, corrupt)
        with open(corrupt, 'r+b') as f:
            f.seek(64)
            b = f.read(1)
            f.seek(64)
            f.write(bytes([b[0] ^ 0xff]))
        rc = _run_grow(corrupt, '--check')
        self.assertNotEqual(rc.returncode, 0)
        self.assertIn('Fletcher-64', rc.stderr)

    def test_real_kernel_apfs_w_open_alloc_commit_and_regrow(self):
        cc = shutil.which('cc') or shutil.which('gcc') or shutil.which('clang')
        if not cc:
            self.skipTest('no host C compiler available')

        harness_c = Path(self.tmp.name) / 'apfs_w_verify.c'
        harness_bin = Path(self.tmp.name) / 'apfs_w_verify'
        harness_c.write_text(r'''
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <unistd.h>

#include "apfs_format.h"
#include "apfs_lib.h"
#include "apfs_node.c"
#include "apfs_w.c"

uint64_t apfs_fletcher64(const uint8_t *data, size_t len) {
    const uint64_t mod = 0xFFFFFFFFULL;
    uint64_t sum1 = 0, sum2 = 0;
    for (size_t i = 0; i + 4 <= len; i += 4) {
        uint32_t w;
        memcpy(&w, data + i, 4);
        sum1 = (sum1 + w) % mod;
        sum2 = (sum2 + sum1) % mod;
    }
    uint64_t c1 = mod - ((sum1 + sum2) % mod);
    uint64_t c2 = mod - ((sum1 + c1) % mod);
    return (c2 << 32) | c1;
}

bool apfs_checksum_ok(const uint8_t *block, uint32_t bs) {
    uint64_t stored;
    if (bs < 8 || (bs % 4) != 0) return false;
    memcpy(&stored, block, 8);
    return apfs_fletcher64(block + 8, bs - 8) == stored;
}

static int f_read(void *ctx, uint64_t off, void *buf, size_t len) {
    int fd = *(int *)ctx;
    ssize_t n = pread(fd, buf, len, (off_t)off);
    return (n == (ssize_t)len) ? 0 : EIO;
}

static int f_write(void *ctx, uint64_t off, const void *buf, size_t len) {
    int fd = *(int *)ctx;
    ssize_t n = pwrite(fd, buf, len, (off_t)off);
    return (n == (ssize_t)len) ? 0 : EIO;
}

static int f_flush(void *ctx) {
    return fsync(*(int *)ctx) == 0 ? 0 : EIO;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const char *path = argv[1];
    uint64_t hint = strtoull(argv[2], NULL, 0);
    uint64_t alloc_n = strtoull(argv[3], NULL, 0);
    int fd = open(path, O_RDWR);
    if (fd < 0) { perror("open"); return 3; }

    struct apfs_dev dev = { .ctx = &fd, .read = f_read, .write = f_write, .flush = f_flush };
    struct apfs_w w;
    int err = apfs_w_open(&w, &dev);
    if (err != 0) {
        fprintf(stderr, "apfs_w_open failed: %d (%s)\n", err, w.why ? w.why : "?");
        close(fd);
        return 4;
    }
    uint64_t free_before = apfs_w_space(&w);
    uint64_t bc = w.block_count;
    uint64_t allocated_addr = 0;
    if (alloc_n > 0) {
        w.hint = hint;
        err = apfs_w_alloc_run(&w, alloc_n, &allocated_addr);
        if (err != 0) {
            fprintf(stderr, "apfs_w_alloc_run failed: %d (%s)\n", err, w.why ? w.why : "?");
            apfs_w_close(&w);
            close(fd);
            return 5;
        }
        /* Also free 1 block from the allocated run so APFS_SFQ_MAIN is non-empty on disk */
        if (alloc_n > 2) {
            err = apfs_w_free(&w, allocated_addr, 1);
            if (err != 0) {
                fprintf(stderr, "apfs_w_free failed: %d\n", err);
                apfs_w_close(&w);
                close(fd);
                return 6;
            }
        }
        err = apfs_w_commit(&w);
        if (err != 0) {
            fprintf(stderr, "apfs_w_commit failed: %d (%s)\n", err, w.why ? w.why : "?");
            apfs_w_close(&w);
            close(fd);
            return 7;
        }
    }
    uint64_t free_after = apfs_w_space(&w);
    uint64_t durable = w.durable;
    apfs_w_close(&w);
    close(fd);
    printf("{\"block_count\":%llu,\"free_before\":%llu,\"free_after\":%llu,\"alloc_addr\":%llu,\"durable\":%llu}\n",
        (unsigned long long)bc, (unsigned long long)free_before, (unsigned long long)free_after,
        (unsigned long long)allocated_addr, (unsigned long long)durable);
    return 0;
}
''', encoding='utf-8')

        comp = subprocess.run(
            [cc, '-O2', '-I', str(APFS_SRC), str(harness_c), '-o', str(harness_bin)],
            capture_output=True, text=True,
        )
        self.assertEqual(comp.returncode, 0, f'C compile failed: {comp.stderr}')

        # Scenario A: grow 300 MiB -> 500 MiB, let kernel apfs_w allocate in newly grown tail & commit, then grow AGAIN to 600 MiB!
        img = Path(self.tmp.name) / 'kernel_roundtrip.img'
        _build_apfs(self.src, img, blocks=76800)  # 300 MiB, 3 chunks
        bc_500m = 500 * 1024 * 1024 // 4096       # 128000 blocks, 4 chunks
        bc_600m = 600 * 1024 * 1024 // 4096       # 153600 blocks, 5 chunks

        r1 = _run_grow(img, '--target-blocks', str(bc_500m), '--extend-file', '--json')
        self.assertEqual(r1.returncode, 0, r1.stderr)
        g1 = json.loads(r1.stdout)

        # Kernel apfs_w opens grown image, allocates 16 blocks starting in newly grown tail (>= 76800), frees 1, commits!
        kw1 = subprocess.run([str(harness_bin), str(img), '76800', '16'], capture_output=True, text=True)
        self.assertEqual(kw1.returncode, 0, kw1.stderr)
        k1 = json.loads(kw1.stdout)
        self.assertEqual(k1['block_count'], bc_500m)
        self.assertEqual(k1['free_before'], g1['new_free_blocks'])
        self.assertGreaterEqual(k1['alloc_addr'], 76800)
        self.assertLess(k1['alloc_addr'], bc_500m)
        self.assertEqual(k1['durable'], 3)  # xid 1 (mkapfs) -> 2 (grow) -> 3 (apfs_w_commit)

        # apfs-grow --check must pass on the image written by real apfs_w_commit (with non-empty free queues!)
        chk1 = _run_grow(img, '--check', '--json')
        self.assertEqual(chk1.returncode, 0, chk1.stderr)
        s1 = json.loads(chk1.stdout)
        self.assertGreater(s1['fq_ip_blocks'], 0)
        self.assertEqual(s1['fq_main_blocks'], 1)

        # Second apfs-grow on top of kernel-committed image (flushes both APFS_SFQ_IP and APFS_SFQ_MAIN!)
        r2 = _run_grow(img, '--target-blocks', str(bc_600m), '--extend-file', '--json')
        self.assertEqual(r2.returncode, 0, r2.stderr)
        g2 = json.loads(r2.stdout)
        self.assertEqual(g2['new_xid'], 4)
        # Net free gain = (bc_600m - bc_500m) + 1 flushed from APFS_SFQ_MAIN
        self.assertEqual(g2['new_free_blocks'], s1['free_blocks'] + (bc_600m - bc_500m) + 1)

        # Kernel apfs_w opens the second-grown image and allocates in chunk 4 (>= 131072) & commits!
        kw2 = subprocess.run([str(harness_bin), str(img), '131072', '8'], capture_output=True, text=True)
        self.assertEqual(kw2.returncode, 0, kw2.stderr)
        k2 = json.loads(kw2.stdout)
        self.assertEqual(k2['block_count'], bc_600m)
        self.assertEqual(k2['free_before'], g2['new_free_blocks'])
        self.assertGreaterEqual(k2['alloc_addr'], 131072)
        self.assertEqual(k2['durable'], 5)

        self.assertEqual(_run_grow(img, '--check').returncode, 0)
        self._assert_files_intact(img)

        # Scenario B: kernel apfs_w opens an image grown with --relocate-ip (verifying old IP reclaim via APFS_SFQ_MAIN!)
        img_rel = Path(self.tmp.name) / 'kernel_reloc.img'
        _build_apfs(self.src, img_rel, blocks=2048)
        rr = _run_grow(img_rel, '--target-bytes', '512MiB', '--extend-file', '--relocate-ip', '--json')
        self.assertEqual(rr.returncode, 0, rr.stderr)
        gr = json.loads(rr.stdout)
        kw3 = subprocess.run([str(harness_bin), str(img_rel), '65536', '12'], capture_output=True, text=True)
        self.assertEqual(kw3.returncode, 0, kw3.stderr)
        k3 = json.loads(kw3.stdout)
        # apfs_w_open() flushed the 6 old IP blocks from APFS_SFQ_MAIN into free_before!
        self.assertEqual(k3['free_before'], gr['new_free_blocks'] + 6)
        self.assertGreaterEqual(k3['alloc_addr'], 65536)
        self.assertEqual(_run_grow(img_rel, '--check').returncode, 0)
        self._assert_files_intact(img_rel)

    def test_ring_wraparound_and_every_modified_block_checksum(self):
        img = Path(self.tmp.name) / 'wrap.img'
        _build_apfs(self.src, img, blocks=2048)  # desc_blocks = 8, data_blocks = 52
        # Perform 10 consecutive grows to force multiple descriptor-ring and data-ring wraps
        cur_blocks = 2048
        for step in range(10):
            before_bytes = img.read_bytes()
            with GROW.ApfsContainer(str(img), writable=False) as c0:
                c0.load_and_verify()
                old_nx_bno = c0.live_nx_bno
                ip_bm_range = range(c0.sm_ip_bm_base, c0.sm_ip_bm_base + c0.sm_ip_bm_block_count)
                old_bm_addrs = {ch['bitmap_addr'] for ch in c0.chunks if ch['bitmap_addr']}
            cur_blocks += 64
            r = _run_grow(img, '--target-blocks', str(cur_blocks), '--extend-file', '--json')
            self.assertEqual(r.returncode, 0, f'step {step}: {r.stderr}')
            after_bytes = img.read_bytes()
            # Every modified block outside raw bitmap blocks (IP bitmap ring / chunk bitmaps) must have valid Fletcher-64
            with GROW.ApfsContainer(str(img), writable=False) as c1:
                c1.load_and_verify()
                new_bm_addrs = {ch['bitmap_addr'] for ch in c1.chunks if ch['bitmap_addr']}
                # Previous checkpoint's live NXSB must NOT have been overwritten in place
                self.assertNotEqual(c1.live_nx_bno, old_nx_bno)
                self.assertEqual(
                    before_bytes[old_nx_bno * 4096:(old_nx_bno + 1) * 4096],
                    after_bytes[old_nx_bno * 4096:(old_nx_bno + 1) * 4096],
                )
                checked = 0
                for bno in range(len(before_bytes) // 4096):
                    old_blk = before_bytes[bno * 4096:(bno + 1) * 4096]
                    new_blk = after_bytes[bno * 4096:(bno + 1) * 4096]
                    if old_blk != new_blk:
                        if bno in ip_bm_range or bno in new_bm_addrs or bno in old_bm_addrs:
                            continue
                        self.assertTrue(
                            GROW.checksum_ok(new_blk),
                            f'step {step}: modified metadata block {bno} failed Fletcher-64',
                        )
                        checked += 1
                self.assertGreaterEqual(checked, 6)  # block 0, live NXSB, CPM, spaceman, reaper, FQs, CIB
        chk = json.loads(_run_grow(img, '--check', '--json').stdout)
        self.assertEqual(chk['xid'], 11)
        self.assertEqual(chk['block_count'], 2048 + 10 * 64)
        self._assert_files_intact(img)


if __name__ == '__main__':
    unittest.main()
