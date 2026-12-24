#!/usr/bin/env python3
"""Turn one dylib of a (pac-stripped) dyld shared cache back into a Mach-O that dyld can load from disk.

    dsc-relink.py CACHE/dyld_shared_cache_arm64e /usr/lib/libBKDM1.dylib OUT.dylib [--target CACHE2/dyld_shared_cache_arm64e]

`ipsw dyld extract` copies the segments, but the cache builder has bound every pointer to other images of that cache.
This keeps the segments at the distances they have in the cache (so all references inside the image stay right) and adds:
  __TEXT_STUBS  stubs for calls out of the image (direct ones, through shared stubs, objc_msgSend$sel), own copies of
                the Objective-C strings the cache shares
  __DATA_GOT    a copy of each shared GOT page the code uses, with the same page offsets, so that only ADRPs change
and chained fixups that bind by name. Undone on the way: direct selector references, preoptimised method lists, method
caches, canonical protocols and the "optimised by dyld" flag. --target checks that every import exists in the
cache the dylib will run with. Everything that cannot be resolved stops the program: nothing is guessed.
Sign the result (ldid -Cadhoc -S). Output contains Apple code: keep it out of git.
"""
import argparse, collections, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dsc_reader import Cache

PG = 0x4000
LEAD = 0x2000


def die(*a):
    sys.exit('dsc-relink: ' + ' '.join(str(x) for x in a))


def sx(v, b):
    return v - (1 << b) if v >> (b - 1) & 1 else v


def adr_page(w, pc):
    return (pc & ~0xfff) + (sx((w >> 5 & 0x7ffff) << 2 | w >> 29 & 3, 21) << 12)


def adrp(rd, pc, to):
    d = (to >> 12) - (pc >> 12)
    if not -(1 << 20) <= d < 1 << 20:
        die('ADRP out of range', hex(pc), hex(to))
    return 0x90000000 | (d & 3) << 29 | (d >> 2 & 0x7ffff) << 5 | rd


def up(v, a):
    return (v + a - 1) & ~(a - 1)


def writes(w, rd):
    """does instruction W end the life of a page address in register RD? An epilogue's ldp from sp does not: the code
    behind it is reached by other paths, on which RD still holds the page"""
    if w & 0x7fc00000 in (0x29400000, 0x28c00000) and w >> 5 & 31 == 31:
        return False
    load = w & 0x0a000000 == 0x08000000
    if load and (not w >> 22 & 1 or w >> 26 & 1) or w & 0x1c000000 == 0x14000000:
        return False                        # stores, floating point loads, branches
    if w & 0x1f000000 == 0x1e000000 or w & 0x9f000000 == 0x0e000000:
        return False                        # floating point and vector arithmetic
    return w & 31 == rd or (w & 0x3e400000 == 0x28400000 and w >> 10 & 31 == rd)


def uleb(v):
    o = b''
    while True:
        b = v & 127
        v >>= 7
        o += bytes([b | (128 if v else 0)])
        if not v:
            return o


def trie(syms):
    """export trie: {name: (flags, offset)}"""
    def build(items):                       # items: [(rest of name, value)] sorted
        node = {'v': None, 'c': []}
        i = 0
        if items and items[0][0] == b'':
            node['v'] = items[0][1]
            i = 1
        while i < len(items):
            j = i
            while j < len(items) and items[j][0][0] == items[i][0][0]:
                j += 1
            pre = os.path.commonprefix([items[i][0], items[j - 1][0]])
            node['c'].append((pre, build([(n[len(pre):], v) for n, v in items[i:j]])))
            i = j
        return node
    root = build(sorted(syms.items()))
    order = []

    def walk(n):
        order.append(n)
        for _, k in n['c']:
            walk(k)
    walk(root)
    for n in order:
        n['o'] = 0

    def enc(n):
        t = uleb(n['v'][0]) + uleb(n['v'][1]) if n['v'] else b''
        return uleb(len(t)) + t + bytes([len(n['c'])]) + b''.join(p + b'\0' + uleb(k['o']) for p, k in n['c'])
    while True:
        o, ch = 0, False
        for n in order:
            if n['o'] != o:
                n['o'], ch = o, True
            o += len(enc(n))
        if not ch:
            return b''.join(enc(n) for n in order)


class Relink:
    def __init__(self, cache, path):
        self.c = c = Cache(cache)
        self.path = path
        self.h = c.path2va.get(path) or die(path, 'is not in this cache')
        self.segs = [s for s in c.segments(self.h) if s[0] != '__LINKEDIT']
        self.text = self.segs[0]
        if self.h % PG != LEAD:
            die('header at', hex(self.h), ': this only does images 8 KB into a 16 KB page')
        self.t0 = self.h - LEAD
        self.buf = {}
        for n, va, vs, *_ in self.segs:
            d = bytearray(c.read(va, vs))
            if len(d) != vs:
                die('segment', n, 'crosses a mapping')
            self.buf[n] = d
        # zero-fill sections hold whatever comes next in the cache file
        for n, va, vs, fo, fs, secs in self.segs:
            for q in secs:
                if q[6] & 0xff in (1, 0xc) and q[2]:
                    self.buf[n][q[1] - va:q[1] - va + q[2]] = bytes(q[2])
        self.sec = {}                       # by section name; the first one, and only for names used once
        for s in self.segs:
            for q in s[5]:
                if q[2]:
                    self.sec.setdefault(q[0], q)
        self.fix = {}               # va -> ('r', target va, high8) | ('b', import index)
        self.imports, self.impidx = [], {}
        self.strs, self.strbuf = {}, bytearray()
        self.stubs, self.stubcode = {}, []
        self.gotslots = {}
        self.stat = collections.Counter()
        self.deps = [(cc, b) for cc, b in c.cmds(self.h) if cc in (0xc, 0x80000018, 0x8000001f)]
        self.depnames = [b[struct.unpack_from('<I', b, 8)[0]:].split(b'\0')[0].decode() for _, b in self.deps]
        self._res = {}

    def inside(self, a):
        return any(s[1] <= a < s[1] + s[2] for s in self.segs)

    # --- imports
    def canon(self, p):
        if p in self.c.path2va:
            return p
        q = p.replace('/Versions/A/', '/')
        return q if q in self.c.path2va else None

    def lookup(self, dep, name, seen=None):
        """address dyld would find for NAME in dylib DEP, re-exports included"""
        k = (dep, name)
        if k in self._res:
            return self._res[k]
        seen = seen or set()
        dep = self.canon(dep)
        if dep is None or dep in seen:
            return None
        seen.add(dep)
        r = None
        e = self.c.exports(dep)[1].get(name)
        subs = [b[struct.unpack_from('<I', b, 8)[0]:].split(b'\0')[0].decode()
                for cc, b in self.c.cmds(self.c.path2va[dep]) if cc in (0xc, 0x80000018, 0x8000001f, 0x20, 0x80000023)]
        if e and e[2]:
            r = self.lookup(subs[e[2][0] - 1], e[2][1], seen)
        elif e:
            r = e[1]
        else:
            for cc, b in self.c.cmds(self.c.path2va[dep]):
                if cc == 0x8000001f:
                    r = self.lookup(b[struct.unpack_from('<I', b, 8)[0]:].split(b'\0')[0].decode(), name, seen)
                    if r:
                        break
        self._res[k] = r
        return r

    def imp(self, target):
        """import index for the exported symbol at TARGET"""
        o = self.c.owner(target)
        if not o:
            die('no image owns', hex(target))
        owner = o[0][1]
        names = self.c.exports(owner)[0].get(target)
        if not names:
            die('no export at', hex(target), 'in', owner, o[1])
        names = sorted(names, key=lambda n: (len(n), n))
        for n in names:
            for i, d in enumerate(self.depnames):
                if self.lookup(d, n) == target:
                    return self._imp(i + 1, n)
        self.depnames.append(owner)
        self.deps.append((0xc, None))
        self.stat['added dylibs'] += 1
        return self._imp(len(self.depnames), names[0])

    def _imp(self, ordinal, n):
        k = (ordinal, n)
        if k not in self.impidx:
            self.impidx[k] = len(self.imports)
            self.imports.append(k)
        return self.impidx[k]

    def point(self, slot, target, high8=0):
        """make SLOT (va) point to TARGET (va in the source cache)"""
        if target == self.h:
            target = self.t0
        if self.inside(target) or target == self.t0:
            self.fix[slot] = ('r', target, high8)
        else:
            if high8:
                die('tagged pointer to another image at', hex(slot))
            self.fix[slot] = ('b', self.imp(target))

    # --- strings
    def string(self, va):
        s = self.c.cstr(va)
        if s not in self.strs:
            self.strs[s] = len(self.strbuf)
            self.strbuf += s + b'\0'
        return self.strs[s]                 # offset; becomes an address when __TEXT_STUBS is laid out

    # --- what a call out of the image does
    def call(self, a, depth=0):
        c = self.c
        if depth > 5:
            die('stub chain too deep at', hex(a))
        o = c.owner(a)
        if o:
            return ('fn', a)
        w = struct.unpack('<6I', c.read(a, 24))
        if w[0] & 0x7c000000 == 0x14000000:
            return self.call(a + 4 * sx(w[0] & 0x3ffffff, 26), depth + 1)
        if w[1] & 0xffe0001f == 0xd2800011 and w[2] == 0xcb115610 and w[3] == 0xd61f0200:
            far = (w[1] >> 5 & 0xffff) << 21
            if w[0] & 0x9f00001f == 0x90000010:
                return self.call(adr_page(w[0], a) - far, depth + 1)
            if w[0] & 0x9f00001f == 0x10000010:
                return self.call(a + sx((w[0] >> 5 & 0x7ffff) << 2 | w[0] >> 29 & 3, 21) - far, depth + 1)
        if w[0] & 0x9f00001f == 0x90000010 and w[1] & 0xffc003ff == 0x91000210 and w[2] == 0xd61f0200:
            return self.call(adr_page(w[0], a) + (w[1] >> 10 & 0xfff), depth + 1)
        if w[0] & 0x9f00001f == 0x90000001:
            if w[1] & 0xffc003ff == 0x91000021:
                sel = adr_page(w[0], a) + (w[1] >> 10 & 0xfff)
            elif w[1] & 0xffc003ff == 0xf9400021:
                sel = c.ptr(adr_page(w[0], a) + ((w[1] >> 10 & 0xfff) << 3))
            else:
                die('unknown objc stub at', hex(a))
            r = self.call(a + 8, depth + 1)
            if r[0] != 'fn' or b'_objc_msgSend' not in self.c.exports(c.owner(r[1])[0][1])[0].get(r[1], []):
                die('objc stub that does not reach objc_msgSend', hex(a))
            return ('msg', sel, r[1])
        if w[0] & 0x9f00001f == 0x90000011 and w[1] & 0xffc003ff == 0x91000231 and w[2] == 0xf9400230:
            return self.call(c.ptr(adr_page(w[0], a) + (w[1] >> 10 & 0xfff)), depth + 1)
        if w[0] & 0x9f00001f == 0x90000010 and w[1] & 0xffc003ff == 0xf9400210:
            return self.call(c.ptr(adr_page(w[0], a) + ((w[1] >> 10 & 0xfff) << 3)), depth + 1)
        die('unknown stub at', hex(a), [hex(x) for x in w])

    def functions(self):
        for cc, b in self.c.cmds(self.h):
            if cc == 0x26:
                off, size = struct.unpack_from('<II', b, 8)
        le = [s for s in self.c.segments(self.h) if s[0] == '__LINKEDIT'][0]
        d = self.c.read(le[1] + off - le[3], size)
        a, i, out = self.h, 0, []
        while i < len(d) and d[i]:
            r = sh = 0
            while True:
                x = d[i]; i += 1
                r |= (x & 127) << sh; sh += 7
                if x < 128:
                    break
            a += r
            out.append(a)
        return out

    # --- the passes
    def data(self):
        c = self.c
        self.selrefs = {}
        q = self.sec['__objc_selrefs']
        for a in range(q[1], q[1] + q[2], 8):
            self.selrefs.setdefault(c.ptr(a), a)
        pl = self.sec.get('__objc_protolist')
        self.protos = {}
        if pl:
            for a in range(pl[1], pl[1] + pl[2], 8):
                p = c.ptr(a)
                self.protos.setdefault(c.cstr(c.ptr(p + 8)), p)
                fo = p + 68                 # flags: canonical and fixed-up marks are the cache's
                self.patch32(fo, self.get32(fo) & 0x1fffffff)
        classes = set()
        cl = self.sec.get('__objc_classlist')
        if cl:
            for a in range(cl[1], cl[1] + cl[2], 8):
                k = c.ptr(a)
                classes |= {k, c.ptr(k)}
        self.strfix = []                    # (slot, string offset)
        for n, va, vs, *_ in self.segs[1:]:
            for a in c.slots(va, va + vs):
                t, raw = c.ptr(a), c.raw(a)
                h8 = 0 if raw >> 63 else raw >> 34 & 0xff
                self.patch64(a, 0)
                o = None if self.inside(t) else c.owner(t)
                if o and o[1] == '__OBJC_RO':
                    if a - 0x18 in classes:
                        self.stat['method caches dropped'] += 1
                        continue
                    if c.exports(o[0][1])[0].get(t):
                        die('exported thing in __OBJC_RO', hex(a))
                    s = c.cstr(t)
                    if len(s) > 4000 or any(b < 9 or b > 126 for b in s):
                        die('not a string:', hex(a), hex(t), s[:40])
                    self.strfix.append((a, self.string(t)))
                    self.stat['string pointers'] += 1
                elif o and o[1] == '__OBJC_RW':
                    nm = c.cstr(c.ptr(t + 8))
                    if nm not in self.protos:
                        die('protocol', nm, 'has no copy in this image')
                    self.fix[a] = ('r', self.protos[nm], 0)
                    self.stat['protocols'] += 1
                else:
                    self.point(a, t, h8)
                    self.stat['data pointers'] += 1
        q = self.sec['__objc_imageinfo']
        self.patch32(q[1] + 4, self.get32(q[1] + 4) & ~0x88)

    def seg_of(self, va):
        for s in self.segs:
            if s[1] <= va < s[1] + s[2]:
                return s
        die('not in the image:', hex(va))

    def patch32(self, va, v):
        s = self.seg_of(va)
        struct.pack_into('<I', self.buf[s[0]], va - s[1], v & 0xffffffff)

    def patch64(self, va, v):
        s = self.seg_of(va)
        struct.pack_into('<Q', self.buf[s[0]], va - s[1], v)

    def get32(self, va):
        s = self.seg_of(va)
        return struct.unpack_from('<I', self.buf[s[0]], va - s[1])[0]

    def methods(self):
        c, q = self.c, self.sec.get('__objc_methlist')
        if not q:
            return
        base = self.selector_base()
        self.mfix = []                      # (field va, string offset)
        a, e = q[1], q[1] + q[2]
        while a + 8 <= e:
            ef, n = struct.unpack('<II', c.read(a, 8))
            if not ef:
                a += 4
                continue
            if ef != 0xe000000f:
                die('method list flags', hex(ef), 'at', hex(a))
            self.patch32(a, 0x8000000c)
            for i in range(n):
                p = a + 8 + 12 * i
                nm, ty, im = struct.unpack('<iii', c.read(p, 12))
                sel, types = base + nm, base + ty
                ref = self.selrefs.get(sel) or die('no selref for', c.cstr(sel))
                self.patch32(p, ref - p)
                t = c.cstr(types)
                if not t or any(b < 0x21 or b > 126 for b in t):
                    die('bad method types', t, hex(p))
                self.mfix.append((p + 4, self.string(types)))
                if im and not self.inside(p + 8 + im):
                    die('method outside the image', hex(p))
                self.stat['methods'] += 1
            a = up(a + 8 + 12 * n, 4)

    def selector_base(self):
        """relative method lists of the cache count from the selector called U+1F92F"""
        o = [i for i in self.c.images if i[1] == '/usr/lib/libobjc.A.dylib'][0]
        s = [s for s in self.c.segments(o[0]) if s[0] == '__OBJC_RO'][0]
        m, off = self.c.find(s[1])
        k = m.find(b'\0' + '\U0001f92f'.encode() + b'\0', off - 1, off + s[2])
        if k < 0:
            die('selector base not found')
        return s[1] + k + 1 - off

    def gotpage(self, page):
        return self.gotslots.setdefault(page, {})

    def code(self):
        c, q = self.c, self.sec['__text']
        base, n = q[1], q[2] // 4
        code = list(struct.unpack(f'<{n}I', c.read(base, 4 * n)))
        out = list(code)
        starts = [a for a in self.functions() if base <= a < base + 4 * n] + [base + 4 * n]
        own = [(s[1] & ~0xfff, s[1] + s[2]) for s in self.segs]
        self.adrps, self.calls = [], []     # (index, page) and (index, stub key), encoded after layout
        self.seluse = collections.defaultdict(list)     # ADRP index -> [(index of the add, selref)]
        for f, fe in zip(starts, starts[1:]):
            i0, i1 = (f - base) // 4, (fe - base) // 4
            for i in range(i0, i1):
                w, pc = code[i], base + 4 * i
                if w & 0x7c000000 == 0x14000000:
                    t = pc + 4 * sx(w & 0x3ffffff, 26)
                    if self.inside(t):
                        continue
                    k = self.call(t)
                    if k[0] == 'msg' and k[1] not in self.selrefs:
                        die('no selref for', c.cstr(k[1]))
                    if k[0] == 'fn' and self.inside(k[1]):
                        out[i] = w & 0xfc000000 | (k[1] - pc) // 4 & 0x3ffffff
                        self.stat['calls back into the image'] += 1
                        continue
                    self.stubs.setdefault(k, len(self.stubs))
                    self.calls.append((i, k))
                    self.stat['calls out'] += 1
                elif w & 0x9f000000 == 0x10000000 and not self.inside(pc + sx((w >> 5 & 0x7ffff) << 2 | w >> 29 & 3, 21)):
                    die('ADR out of the image at', hex(pc))
                elif w & 0x9f000000 == 0x90000000:
                    page = adr_page(w, pc)
                    if page == self.h & ~0xfff:
                        out[i] = adrp(w & 31, pc, self.t0)
                        for j in range(i + 1, min(i + 8, i1)):
                            if code[j] & 0xffc003e0 == 0x91000000 | (w & 31) << 5 and code[j] >> 10 & 0xfff:
                                die('header page used with an offset at', hex(pc))
                        self.stat['header references'] += 1
                        continue
                    if any(l <= page < e for l, e in own):
                        continue
                    self.adrps.append((i, page))
                    self.users(code, base, i, i1, w & 31, page)
        self.outcode = out
        self.textsec = q

    def users(self, code, base, i, end, rd, page):
        """every load or add that uses the page ADRP i put into register rd"""
        c, slots, found = self.c, self.gotpage(page), 0
        for j in range(i + 1, end):
            w = code[j]
            rn, off = w >> 5 & 31, w >> 10 & 0xfff
            if rn == rd and w & 0xffc00000 == 0xf9400000:                      # ldr x, [rd, #off]
                self.slot(page, off * 8, slots)
                found += 1
            elif rn == rd and w & 0xffc00000 == 0x91000000:                    # add x, rd, #off
                t = page + off
                o = c.owner(t)
                if o is None:
                    self.slot(page, off, slots)
                elif o[1] == '__OBJC_RO':
                    ref = self.selrefs.get(t) or die('no selref for', c.cstr(t), 'at', hex(base + 4 * j))
                    self.seluse[i].append((j, ref))
                    self.stat['direct selectors'] += 1
                else:
                    names = c.exports(o[0][1])[0].get(t)
                    die('direct address of', names, o, 'at', hex(base + 4 * j))
                found += 1
            elif rn == rd and w & 0x3b000000 == 0x39000000:                    # other load/store with offset
                die('unexpected access through a shared page at', hex(base + 4 * j), hex(w))
            if writes(w, rd):
                break
        if not found:
            die('no use found for the ADRP at', hex(base + 4 * i), hex(page))

    def slot(self, page, off, slots):
        if off in slots:
            return
        va = page + off
        if va not in self.pageslots(page):
            die('not a pointer slot:', hex(va))
        slots[off] = self.c.ptr(va)

    def pageslots(self, page):
        if not hasattr(self, '_ps'):
            self._ps = {}
        if page not in self._ps:
            self._ps[page] = set(self.c.slots(page, page + 0x1000))
        return self._ps[page]

    def extslot(self, va):
        """is VA a shared GOT slot? then note that we need a copy"""
        if va & 7 or self.inside(va) or not self.c.find(va) or self.c.owner(va) or va not in self.pageslots(va & ~0xfff):
            return False
        self.slot(va & ~0xfff, va & 0xfff, self.gotpage(va & ~0xfff))
        return True

    def tables(self):
        """32-bit references from __TEXT to shared GOT slots: unwind personalities, exception types, Swift metadata"""
        c = self.c
        self.rel = []                       # (field va, base va or None = from the header, slot va, low bits)
        u = self.sec.get('__unwind_info')
        lsda = []
        if u:
            b = u[1]
            h = struct.unpack('<7I', c.read(b, 28))
            for i in range(h[4]):
                f = b + h[3] + 4 * i
                s = self.h + c.u32(f)
                if self.inside(s):
                    self.patch32(f, c.u32(f) + LEAD)
                elif self.extslot(s):
                    self.rel.append((f, None, s, 0))
                else:
                    die('personality', hex(s))
            idx = [struct.unpack('<III', c.read(b + h[5] + 12 * i, 12)) for i in range(h[6])]
            for i, (fo, sp, ls) in enumerate(idx):
                self.patch32(b + h[5] + 12 * i, fo + LEAD)
                if sp:
                    kind = c.u32(b + sp)
                    if kind == 2:
                        eo, ec = struct.unpack('<HH', c.read(b + sp + 4, 4))
                        for k in range(ec):
                            f = b + sp + eo + 8 * k
                            self.patch32(f, c.u32(f) + LEAD)
                    elif kind != 3:
                        die('unwind page kind', kind)
            for f in range(b + idx[0][2], b + idx[-1][2], 8):
                fn, ls = struct.unpack('<II', c.read(f, 8))
                self.patch32(f, fn + LEAD)
                self.patch32(f + 4, ls + LEAD)
                lsda.append(self.h + ls)
        for a in set(lsda):
            self.lsda(a)
        for q in self.text[5]:              # not self.sec: __const exists in three segments
            n = q[0]
            if not q[2] or n in (
                    '__text', '__cstring', '__oslogstring', '__ustring', '__unwind_info', '__objc_methlist',
                    '__gcc_except_tab', '__eh_frame', '__swift5_reflstr'):
                continue
            if n == '__swift5_typeref':
                d, i = c.read(q[1], q[2]), 0
                while i < len(d):
                    if 1 <= d[i] <= 0x17:
                        self.swift(q[1] + i + 1, n)
                        i += 5
                    elif 0x18 <= d[i] <= 0x1f:
                        die('absolute symbolic reference')
                    else:
                        i += 1
                continue
            for f in range(q[1], q[1] + q[2] - 3, 4):
                self.swift(f, n)

    def swift(self, f, n):
        v = self.c.i32(f)
        for low in (0, 1, 2, 3):
            if (f + v) & 7 == low and self.extslot(f + v - low):
                self.rel.append((f, f, f + v - low, low))
                self.stat[f'relative GOT references in {n}'] += 1

    def lsda(self, a):
        c = self.c

        def ul(p):
            r = sh = 0
            while True:
                x = c.read(p, 1)[0]; p += 1
                r |= (x & 127) << sh; sh += 7
                if x < 128:
                    return r, p
        if c.read(a, 1)[0] != 0xff:
            die('LSDA with a landing pad base', hex(a))
        enc = c.read(a + 1, 1)[0]
        if enc == 0xff:
            return
        off, p = ul(a + 2)
        tt = p + off
        if c.read(p, 1)[0] != 1:
            die('call site encoding', hex(a))
        ln, p = ul(p + 1)
        act, q = p + ln, p
        tops, seen = [], set()
        while q < act:
            for _ in range(3):
                _, q = ul(q)
            v, q = ul(q)
            if v:
                tops.append(act + v - 1)
        most = 0
        while tops:
            r = tops.pop()
            if r in seen:
                continue
            seen.add(r)

            def sl(p):
                v, e = ul(p)
                return sx(v, 7 * (e - p)), e
            f, r2 = sl(r)
            nx, _ = sl(r2)
            most = max(most, f)
            if f < 0:
                die('exception specification', hex(a))
            if nx:
                tops.append(r2 + nx)
        for i in range(1, most + 1):
            f = tt - 4 * i
            v = c.i32(f)
            if v == 0:
                continue
            if enc != 0x9b:
                die('type encoding', hex(enc))
            if self.inside(f + v):
                continue
            if not self.extslot(f + v):
                die('exception type', hex(f), hex(f + v))
            self.rel.append((f, f, f + v, 0))
            self.stat['exception types'] += 1

    # --- layout and output
    def layout(self):
        c = self.c
        end = up(self.text[1] + self.text[2], PG)
        self.stubva = end
        pos, self.stubat = end, {}
        for k in self.stubs:
            self.stubat[k] = pos
            pos += 16 if k[0] == 'fn' else 32
        self.strva = pos
        self.stubend = up(pos + len(self.strbuf), PG)
        self.gotva = self.stubend
        self.pageat = {p: self.gotva + 0x1000 * i for i, p in enumerate(sorted(self.gotslots))}
        pos = self.gotva + 0x1000 * len(self.pageat)
        self.lazy = {}
        for k in self.stubs:
            t = k[-1]
            if t not in self.lazy:
                self.lazy[t] = pos
                self.point(pos, t)
                pos += 8
        self.gotend = up(pos, PG)
        if self.gotend > min(s[1] for s in self.segs[1:]) & ~(PG - 1):
            die('no room between __TEXT and the data')
        got = bytearray(self.gotend - self.gotva)
        for p, slots in self.gotslots.items():
            for o in range(0, 0x1000, 8):       # unused: an address that faults and names itself
                struct.pack_into('<Q', got, self.pageat[p] - self.gotva + o, 0x00dead0000000000 | (p + o) & 0xffffffff)
            for o, t in slots.items():
                va = self.pageat[p] + o
                struct.pack_into('<Q', got, va - self.gotva, 0)
                self.point(va, t)
        self.got = got
        for a, s in self.strfix:
            self.fix[a] = ('s', self.strva + s, 0)
        for f, s in self.mfix:
            self.patch32(f, self.strva + s - f)
        for f, b, slot, low in self.rel:
            va = self.pageat[slot & ~0xfff] + (slot & 0xfff) + low
            self.patch32(f, va - (self.t0 if b is None else b))
        code = bytearray()
        for k in self.stubs:
            a = self.stubat[k]
            w = []
            if k[0] == 'msg':
                r = self.selrefs[k[1]]
                w = [adrp(1, a, r), 0xf9400021 | (r & 0xfff) // 8 << 10]
            g = self.lazy[k[-1]]
            w += [adrp(16, a + 4 * len(w), g), 0xf9400210 | (g & 0xfff) // 8 << 10, 0xd61f0200]
            w += [0xd4200020] * ((4 if k[0] == 'fn' else 8) - len(w))
            code += struct.pack(f'<{len(w)}I', *w)
        self.stubbytes = bytes(code)
        base = self.textsec[1]
        for i, page in self.adrps:
            self.outcode[i] = adrp(self.outcode[i] & 31, base + 4 * i, self.pageat[page])
        for i, k in self.calls:
            d = self.stubat[k] - (base + 4 * i)
            self.outcode[i] = self.outcode[i] & 0xfc000000 | d // 4 & 0x3ffffff
        o = base - self.text[1]
        self.buf['__TEXT'][o:o + 4 * len(self.outcode)] = struct.pack(f'<{len(self.outcode)}I', *self.outcode)

    def write(self, out):
        c = self.c
        segs = []                           # name, vmaddr, data, prot, sections
        t = bytearray(LEAD) + self.buf['__TEXT']
        t[LEAD:self.sec['__text'][1] - self.t0] = bytes(self.sec['__text'][1] - self.t0 - LEAD)
        segs.append(['__TEXT', self.t0, t, 5, [q for q in self.text[5] if q[2]]])
        st = self.stubbytes + bytes(self.strbuf)
        segs.append(['__TEXT_STUBS', self.stubva, bytearray(st), 5,
                     [('__stubs', self.stubva, len(self.stubbytes), 0, 4, 0, 0, 0x80000400, 0, 0),
                      ('__objc_methname', self.strva, len(self.strbuf), 0, 0, 0, 0, 2, 0, 0)]])
        segs.append(['__DATA_GOT', self.gotva, self.got, 3, [('__got', self.gotva, len(self.got), 0, 3, 0, 0, 0, 0, 0)]])
        for n, va, vs, fo, fs, secs in sorted(self.segs[1:], key=lambda s: s[1]):
            lead = va & (PG - 1)
            segs.append([n, va - lead, bytearray(lead) + self.buf[n], 3, [q for q in secs if q[2]]])
        off = 0
        for s in segs:
            s[2] += bytes(up(len(s[2]), PG) - len(s[2]))
            s.append(off)
            off += len(s[2])
        for a, b in zip(segs, segs[1:]):
            if a[1] + len(a[2]) > b[1]:
                die('segments overlap', a[0], b[0])
        # chained fixups
        names, nameoff = bytearray(b'\0'), []
        for o, n in self.imports:
            nameoff.append(len(names))
            names += n + b'\0'
        imps = b''
        for (o, n), no in zip(self.imports, nameoff):
            weak = self.deps[o - 1][0] == 0x80000018
            if o > 0xf0 or no >= 1 << 23:
                die('import table limits')
            imps += struct.pack('<I', o | weak << 8 | no << 9)
        starts, blobs = [], []
        by = collections.defaultdict(list)
        for a in self.fix:
            by[next(i for i, s in enumerate(segs) if s[1] <= a < s[1] + len(s[2]))].append(a)
        for i, s in enumerate(segs):
            if not by[i]:
                starts.append(None)
                continue
            pages = [0xffff] * (len(s[2]) // PG)
            al = sorted(by[i])
            for k, a in enumerate(al):
                o = a - s[1]
                if a & 7:
                    die('unaligned fixup', hex(a))
                if pages[o // PG] == 0xffff:
                    pages[o // PG] = o % PG
                nx = al[k + 1] - a if k + 1 < len(al) and (al[k + 1] - s[1]) // PG == o // PG else 0
                f = self.fix[a]
                if f[0] == 'b':
                    v = f[1] | (nx // 8) << 51 | 1 << 62
                else:
                    v = f[1] - self.t0 | f[2] << 43 | (nx // 8) << 51
                    if not 0 <= f[1] - self.t0 < 1 << 43:
                        die('rebase range')
                struct.pack_into('<Q', s[2], o, v)
            blobs.append(struct.pack('<IHHQIH', 22 + 2 * len(pages), PG, 12, s[1] - self.t0, 0, len(pages)) +
                         struct.pack(f'<{len(pages)}H', *pages))
            starts.append(len(blobs) - 1)
        nseg = len(segs) + 1
        so = up(4 + 4 * nseg, 8)
        info, body = [], b''
        for x in starts + [None]:
            if x is None:
                info.append(0)
            else:
                info.append(so + len(body))
                body += blobs[x] + bytes(-len(blobs[x]) % 8)
        sb = struct.pack(f'<I{nseg}I', nseg, *info)
        sb += bytes(so - len(sb)) + body
        io = 32 + len(sb)
        fx = struct.pack('<7I', 0, 32, io, io + len(imps), len(self.imports), 1, 0) + bytes(4) + sb + imps + bytes(names)
        ex = {}
        for n, (fl, a, re) in c.exports(self.path)[1].items():
            if re or fl & ~4:
                die('export kind', n, fl)
            ex[n] = (fl, a - self.t0)
        tr = trie(ex)
        le = bytearray(fx)
        le += bytes(-len(le) % 8)
        tro = len(le)
        le += tr
        le += bytes(-len(le) % 8)
        syo = len(le)                       # exported symbols, for crash logs
        st = bytearray(b'\0')
        en = sorted(ex.items())
        for n, (fl, a) in en:
            si = next(i + 1 for i, q in enumerate(q for s in segs for q in s[4]) if q[1] <= a + self.t0 < q[1] + q[2])
            le += struct.pack('<IBBHQ', len(st), 0xf, si, 0, a + self.t0)
            st += n + b'\0'
        sto = len(le)
        le += st + bytes(-len(st) % 16)
        # load commands
        lc = []
        for s in segs:
            b = struct.pack('<16sQQQQIIII', s[0].encode(), s[1], len(s[2]), s[5], len(s[2]), s[3], s[3], len(s[4]),
                            0x10 if s[0].endswith('_CONST') else 0)     # SG_READ_ONLY: dyld insists
            for q in s[4]:
                ty = q[7] if s[0].endswith(('STUBS', 'GOT')) else q[6]
                if ty & 0xff in (1, 0xc, 8, 6, 7):  # zero-fill is stored; stub/pointer types need an indirect table
                    ty &= ~0xff
                b += struct.pack('<16s16sQQIIIIIIII', q[0].encode(), s[0].encode(), q[1], q[2], s[5] + q[1] - s[1],
                                 q[4] if s[0].endswith(('STUBS', 'GOT')) else q[4], 0, 0, ty, 0, 0, 0)
            lc.append((0x19, b))
        lc.append((0x19, struct.pack('<16sQQQQIIII', b'__LINKEDIT', segs[-1][1] + len(segs[-1][2]), up(len(le), PG), off,
                                     len(le), 1, 1, 0, 0)))

        def dy(cc, name, b=None):
            r = struct.pack('<IIII', 24, *(struct.unpack_from('<III', b, 12) if b else (2, 0x10000, 0x10000))) + name.encode() + b'\0'
            return cc, r + bytes(-len(r) % 8)
        for cc, b in c.cmds(self.h):
            if cc == 0xd:
                lc.append(dy(0xd, self.path, b))
        lc.append((0x80000034, struct.pack('<II', off, len(fx))))
        lc.append((0x80000033, struct.pack('<II', off + tro, len(tr))))
        lc.append((2, struct.pack('<IIII', off + syo, len(en), off + sto, len(st))))
        lc.append((0xb, struct.pack('<18I', 0, 0, 0, len(en), len(en), 0, *([0] * 12))))
        for cc, b in c.cmds(self.h):
            if cc == 0x1b:
                lc.append((cc, bytes([b[8] ^ 0xff]) + b[9:]))     # our own UUID: this is not Apple's file
            elif cc in (0x32, 0x2a):
                lc.append((cc, b[8:]))
        for (cc, b), n in zip(self.deps, self.depnames):
            lc.append(dy(cc, n, b))
        cmds = b''.join(struct.pack('<II', cc, 8 + len(b)) + b for cc, b in lc)
        hd = struct.pack('<IiIIIIII', 0xfeedfacf, 0x0100000c, 0x80000002, 6, len(lc), len(cmds),
                         struct.unpack('<I', c.read(self.h + 24, 4))[0] & 0x7fffffff, 0)
        if len(hd + cmds) + 64 > LEAD + 0x1000:
            die('load commands do not fit:', len(cmds))
        segs[0][2][0:len(hd + cmds)] = hd + cmds
        if self.sec['__text'][1] - self.t0 < len(hd + cmds) + 64:
            die('load commands reach __text')
        with open(out, 'wb') as f:
            for s in segs:
                f.write(s[2])
            f.write(le)
        return segs

    def selectors(self):
        """The cache turned loads of a selector into its address (`add x, page, #sel`). libobjc registers only the strings
        in __objc_selrefs, so load from there again; one ADRP can do that if its users' selrefs share a page."""
        base = self.textsec[1]
        for i, uses in self.seluse.items():
            pages = {r & ~0xfff for _, r in uses}
            if len(pages) != 1:
                die('selrefs on different pages for the ADRP at', hex(base + 4 * i))
            rd = self.outcode[i] & 31
            self.outcode[i] = adrp(rd, base + 4 * i, pages.pop())
            for j, r in uses:
                self.outcode[j] = 0xf9400000 | (r & 0xfff) // 8 << 10 | rd << 5 | self.outcode[j] & 31
        for i, page in self.adrps:
            if i in self.seluse and self.gotslots.get(page):
                die('selectors and pointers through one page', hex(page))
        self.adrps = [x for x in self.adrps if x[0] not in self.seluse]
        self.gotslots = {p: v for p, v in self.gotslots.items() if v}


def verify(path, r, segs):
    """Read the written file back, bind it the way dyld would, and compare what it does with the cache it came from."""
    d = open(path, 'rb').read()
    c = r.c
    mem = [(s[1], len(s[2]), s[5]) for s in segs]

    def at(va):
        for a, n, o in mem:
            if a <= va < a + n:
                return o + va - a
        die('verify: address', hex(va))
    u32 = lambda va: struct.unpack_from('<I', d, at(va))[0]
    off, fixoff, i = 32, 0, 0
    libs = []
    for _ in range(struct.unpack_from('<I', d, 16)[0]):
        cc, n = struct.unpack_from('<II', d, off)
        if cc == 0x80000034:
            fixoff = struct.unpack_from('<I', d, off + 8)[0]
        if cc in (0xc, 0x80000018, 0x8000001f):
            libs.append(d[off + struct.unpack_from('<I', d, off + 8)[0]:].split(b'\0', 1)[0].decode())
        off += n
    _, so, io, no, ni, fmt, _ = struct.unpack_from('<7I', d, fixoff)
    imp = []
    for k in range(ni):
        v = struct.unpack_from('<I', d, fixoff + io + 4 * k)[0]
        b = fixoff + no + (v >> 9)
        imp.append(r.lookup(libs[(v & 0xff) - 1], d[b:d.index(b'\0', b)]) or die('verify: import', k))
    val = {}
    for k in range(struct.unpack_from('<I', d, fixoff + so)[0]):
        o = struct.unpack_from('<I', d, fixoff + so + 4 + 4 * k)[0]
        if not o:
            continue
        o += fixoff + so
        size, pg, pf, segoff, _, pc = struct.unpack_from('<IHHQIH', d, o)
        for p in range(pc):
            st = struct.unpack_from('<H', d, o + 22 + 2 * p)[0]
            if st == 0xffff:
                continue
            a = r.t0 + segoff + p * pg + st
            while True:
                v = struct.unpack_from('<Q', d, at(a))[0]
                val[a] = imp[v & 0xffffff] if v >> 62 & 1 else r.t0 + (v & (1 << 43) - 1)
                nx = v >> 51 & 0x7ff
                if not nx:
                    break
                a += nx * 8
    if len(val) != len(r.fix):
        die('verify: fixups', len(val), len(r.fix))

    def same(new, old, where):
        """does address NEW in our file mean the same as OLD in the cache?"""
        if new == old or (old == r.h and new == r.t0):
            return
        o = c.owner(old)
        if o and o[1] == '__OBJC_RO':
            x = at(new)
            if d[x:d.index(b'\0', x)] == c.cstr(old):
                return
        if o and o[1] == '__OBJC_RW' and c.cstr(c.ptr(old + 8)) == d[at(val[new + 8]):].split(b'\0', 1)[0]:
            return
        die('verify:', where, hex(new), 'is not', hex(old))
    n, unsure, rels = collections.Counter(), [], {x[0] for x in r.rel}
    for _, va, vs, *_ in r.segs[1:]:
        for a in c.slots(va, va + vs):
            if a in val:
                same(val[a], c.ptr(a), f'pointer at {a:#x}')
                n['pointers'] += 1
            else:
                n['dropped (method caches)'] += 1
    for q in r.text[5]:
        if not q[2] or q[0] in ('__text', '__cstring', '__oslogstring', '__ustring', '__objc_methlist', '__swift5_reflstr'):
            continue
        for a in range(q[1], q[1] + q[2] - 3, 1 if q[0] == '__swift5_typeref' else 4):
            v, x = c.i32(a), struct.unpack_from('<i', d, at(a))[0]
            t = a + v & ~7
            if q[0] == '__unwind_info':
                continue
            if v == x:
                if v and not r.inside(t) and c.find(t) and c.owner(t) is None and t in r.pageslots(t & ~0xfff):
                    unsure.append((q[0], hex(a), hex(v & 0xffffffff)))
            elif q[0] != '__swift5_typeref' or a in rels:
                same(val.get(a + x & ~7, 0), c.ptr(t), f'relative reference at {a:#x}')
                n['relative references'] += 1
    q = r.textsec
    old = struct.unpack(f'<{q[2] // 4}I', c.read(q[1], q[2]))
    new = struct.unpack_from(f'<{q[2] // 4}I', d, at(q[1]))
    pages = {}                              # register -> (old page, new page), in code order
    for i, (w, x) in enumerate(zip(old, new)):
        pc = q[1] + 4 * i
        if w & 0x9f000000 == 0x90000000:
            pages[w & 31] = (adr_page(w, pc), adr_page(x, pc))
            if (w ^ x) & 0x9f00001f:
                die('verify: ADRP', hex(pc))
            continue
        if w & 0x7c000000 == 0x14000000 and not r.inside(pc + 4 * sx(w & 0x3ffffff, 26)):
            k = r.call(pc + 4 * sx(w & 0x3ffffff, 26))
            t = pc + 4 * sx(x & 0x3ffffff, 26)
            if x >> 26 != w >> 26:
                die('verify: branch kind', hex(pc))
            if k[0] == 'msg':
                a, b = u32(t), u32(t + 4)
                same(val[adr_page(a, t) + (b >> 10 & 0xfff) * 8], k[1], f'selector at {pc:#x}')
                if (a & 31, b & 1023) != (1, 33):
                    die('verify: objc stub', hex(t))
                t += 8
            if r.segs[0][1] <= t < r.stubva:
                same(t, k[-1], f'call at {pc:#x}')
            else:
                a, b = u32(t), u32(t + 4)
                if (a & 31, b & 1023, u32(t + 8)) != (16, 528, 0xd61f0200):
                    die('verify: stub', hex(t))
                same(val[adr_page(a, t) + (b >> 10 & 0xfff) * 8], k[-1], f'call at {pc:#x}')
            n['calls'] += 1
            continue
        rn = w >> 5 & 31
        if rn in pages and pages[rn][0] != pages[rn][1] and w & 0xffc00000 in (0xf9400000, 0x91000000):
            po, pn = pages[rn]
            load = w >> 22 == 0xf9400000 >> 22
            o = po + (w >> 10 & 0xfff) * (8 if load else 1)
            m = pn + (x >> 10 & 0xfff) * (8 if x >> 22 == 0xf9400000 >> 22 else 1)
            if po == r.h:
                n['header references'] += 1
            elif load:
                if o in r.pageslots(po):
                    same(val.get(m, 0), c.ptr(o), f'load at {pc:#x}')
                    n['loads'] += 1
            elif x != w:
                same(val[m], o, f'selector load at {pc:#x}')
                n['selector loads'] += 1
            elif o in r.pageslots(po):
                same(val.get(m, 0), c.ptr(o), f'slot address at {pc:#x}')
                n['slot addresses'] += 1
            if writes(w, rn):
                del pages[rn]
            continue
        for g in [g for g in pages if writes(w, g)]:
            del pages[g]
        if w != x:
            die('verify: instruction changed at', hex(pc), hex(w), hex(x))
    if unsure:
        print('left alone, but could be references to shared slots:', unsure[:12], len(unsure))
    print('read back and compared:', ', '.join(f'{v} {k}' for k, v in n.items()))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cache'); ap.add_argument('image'); ap.add_argument('out'); ap.add_argument('--target')
    a = ap.parse_args()
    r = Relink(a.cache, a.image)
    r.data()
    r.methods()
    r.code()
    r.selectors()
    r.tables()
    r.layout()
    segs = r.write(a.out)
    for k, v in sorted(r.stat.items()):
        print(f'{v:6} {k}')
    print(f'{len(r.stubs):6} stubs, {len(r.gotslots)} GOT pages, {len(r.imports)} imports, {len(r.strbuf)} bytes of strings')
    for s in segs:
        print(f'  {s[0]:14} {s[1]:#x} {len(s[2]):#x}')
    verify(a.out, r, segs)
    if a.target:
        r.c = t = Cache(a.target)
        r._res = {}
        miss = [(r.depnames[o - 1], n.decode()) for o, n in r.imports if not r.lookup(r.depnames[o - 1], n)]
        if miss:
            die('not in the target cache:', miss[:20])
        print(f'all {len(r.imports)} imports exist in the target cache')


main()
