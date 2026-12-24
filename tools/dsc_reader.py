#!/usr/bin/env python3
"""Read-only view of a split arm64e dyld shared cache (iOS 27, slide info v5): memory by address, pointer slots,
images, sections and exports. Used by tools/dsc-relink.py."""
import bisect, glob, mmap, os, struct

BASE = 0x180000000


class Cache:
    def __init__(self, main):
        self.maps = []          # (va, size, mmap, fileoff)
        self.slides = []        # (va, size, mmap, info fileoff)
        for p in sorted(glob.glob(main + '*')):
            if p.endswith(('.map', '.a2s', '.atlas', '.symbols')):
                continue
            f = open(p, 'rb')
            m = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
            if m[:4] != b'dyld':
                continue
            off, cnt = struct.unpack_from('<II', m, 0x138)
            for i in range(cnt):
                va, size, fo, so, ss, fl, mp, ip = struct.unpack_from('<QQQQQQII', m, off + 56 * i)
                self.maps.append((va, size, m, fo))
                if ss:
                    self.slides.append((va, size, m, so))
            if p == main:
                self.main = m
        self.maps.sort(key=lambda x: x[0])
        self.starts = [x[0] for x in self.maps]
        self._images()
        self._exports = {}

    def find(self, va):
        i = bisect.bisect_right(self.starts, va) - 1
        if i >= 0:
            a, s, m, fo = self.maps[i]
            if a <= va < a + s:
                return m, fo + va - a
        return None

    def read(self, va, n):
        m, o = self.find(va)
        return m[o:o + n]

    def u32(self, va):
        return struct.unpack('<I', self.read(va, 4))[0]

    def i32(self, va):
        return struct.unpack('<i', self.read(va, 4))[0]

    def raw(self, va):
        return struct.unpack('<Q', self.read(va, 8))[0]

    def ptr(self, va):
        """target of a pointer slot (0 for a null one)"""
        v = self.raw(va)
        return 0 if v == 0 else BASE + (v & 0x3ffffffff)

    def cstr(self, va):
        m, o = self.find(va)
        return m[o:m.find(b'\0', o)]

    def slots(self, lo, hi):
        """addresses in [lo, hi) that hold a pointer, from the slide chains"""
        out = []
        for va, size, m, so in self.slides:
            if va >= hi or va + size <= lo:
                continue
            ver, psz, cnt, _, add = struct.unpack_from('<IIIIQ', m, so)
            assert ver == 5, ver
            for pg in range(max(0, (lo - va) // psz), min(cnt, (hi - va + psz - 1) // psz)):
                st = struct.unpack_from('<H', m, so + 24 + 2 * pg)[0]
                if st == 0xffff:
                    continue
                a = va + pg * psz + st
                while True:
                    v = self.raw(a)
                    if lo <= a < hi:
                        out.append(a)
                    nx = (v >> 52) & 0x7ff
                    if not nx:
                        break
                    a += nx * 8
        return sorted(out)

    def _images(self):
        m = self.main
        self.images = []
        off, cnt = struct.unpack_from('<II', m, 0x1c0)
        for i in range(cnt):
            a, _, _, po, _ = struct.unpack_from('<QQQII', m, off + 32 * i)
            self.images.append((a, m[po:m.find(b'\0', po)].decode()))
        self.path2va = {p: a for a, p in self.images}
        self.segs = []          # (va, size, image index, segname)
        for i, (a, p) in enumerate(self.images):
            for n, sva, vs, fo, fs, secs in self.segments(a):
                if n != '__LINKEDIT':
                    self.segs.append((sva, vs, i, n))
        self.segs.sort()
        self.segstart = [s[0] for s in self.segs]

    def segments(self, hdr):
        n = self.u32(hdr + 16)
        o = hdr + 32
        out = []
        for _ in range(n):
            c, s = struct.unpack('<II', self.read(o, 8))
            if c == 0x19:
                b = self.read(o, s)
                nm = b[8:24].rstrip(b'\0').decode()
                va, vs, fo, fs, mp, ip, ns, fl = struct.unpack_from('<QQQQIIII', b, 24)
                secs = []
                for k in range(ns):
                    q = 72 + 80 * k
                    secs.append((b[q:q + 16].rstrip(b'\0').decode(), *struct.unpack_from('<QQIIIIIII', b, q + 32)))
                out.append((nm, va, vs, fo, fs, secs))
            o += s
        return out

    def cmds(self, hdr):
        o = hdr + 32
        for _ in range(self.u32(hdr + 16)):
            c, s = struct.unpack('<II', self.read(o, 8))
            yield c, self.read(o, s)
            o += s

    def owner(self, va):
        i = bisect.bisect_right(self.segstart, va) - 1
        if i >= 0 and self.segs[i][0] <= va < self.segs[i][0] + self.segs[i][1]:
            return self.images[self.segs[i][2]], self.segs[i][3]
        return None

    def exports(self, path):
        """{address: [names]} and {name: (flags, address or None, reexport (ordinal, name))}"""
        if path in self._exports:
            return self._exports[path]
        hdr = self.path2va[path]
        le = [s for s in self.segments(hdr) if s[0] == '__LINKEDIT'][0]
        off = size = 0
        for c, b in self.cmds(hdr):
            if c == 0x80000033:
                off, size = struct.unpack_from('<II', b, 8)
            elif c in (0x22, 0x80000022):
                off, size = struct.unpack_from('<II', b, 40)
        names, addrs = {}, {}
        if size:
            t = self.read(le[1] + off - le[3], size)

            def uleb(p):
                r = sh = 0
                while True:
                    x = t[p]; p += 1
                    r |= (x & 127) << sh; sh += 7
                    if x < 128:
                        return r, p
            stack = [(0, b'')]
            while stack:
                p, pre = stack.pop()
                ts, p = uleb(p)
                q = p + ts
                if ts:
                    fl, p = uleb(p)
                    if fl & 8:
                        od, p = uleb(p)
                        nm = t[p:t.index(b'\0', p)]
                        names[pre] = (fl, None, (od, nm or pre))
                    else:
                        v, p = uleb(p)
                        a = v if (fl & 3) == 2 else hdr + v
                        names[pre] = (fl, a, None)
                        addrs.setdefault(a, []).append(pre)
                        if fl & 0x10:
                            r, p = uleb(p)
                            addrs.setdefault(hdr + r, []).append(pre)
                n = t[q]; q += 1
                for _ in range(n):
                    e = t.index(b'\0', q)
                    s = t[q:e]
                    c, q = uleb(e + 1)
                    stack.append((c, pre + s))
        self._exports[path] = (addrs, names)
        return self._exports[path]
