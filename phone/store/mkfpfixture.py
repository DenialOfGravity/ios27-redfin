#!/usr/bin/env python3
"""mkfixture.py — build a fake FairPlay-encrypted app bundle to test sweetfpdecrypt.

Creates <out>/Test.app with:
  Test                      thin arm64e Mach-O, LC_ENCRYPTION_INFO_64 cryptid=1,
                            3 encrypted pages at cryptoff=0x2000
  SC_Info/Test.sinf         sinf{frma,schm,schi{name,iviv,priv}} -> app key
  SC_Info/Test.v5.supf      v5 per-page records
Usage: mkfixture.py <out-dir> [cred.hex]
"""
import os, struct, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives import hashes

TAG = lambda s: struct.pack("<4s", s.encode())

def finish(inp: bytes) -> bytes:
    f = struct.unpack("<8H", inp)
    def m32(x): return x & 0xffffffff
    v1 = f[0]
    v2 = m32(f[1] + v1)
    v3 = m32(((v2 >> 16) | 0x68547c2e) ^ m32(v2 * v2))
    v4 = m32(f[3] + f[2])
    v5 = m32(((v4 >> 16) | 0x7e05e1de) ^ m32(v4 * v4))
    v6 = m32(f[5] + f[4])
    v7 = m32(m32(v6 * v6) ^ (v6 >> 16) ^ 0xd495038b)
    v8 = m32(f[7] + f[6])
    v9 = m32(m32(v8 * v8) ^ (v8 >> 16) ^ 0x0ab24add)
    v10 = m32((v3 >> 16) + (v5 & 0xffff))
    v11 = m32(((v10 >> 16) | 0x68547c2e) ^ m32(v10 * v10))
    v12 = m32((v5 >> 16) + (v3 & 0xffff))
    v13 = m32(((v12 >> 16) | 0x7e05e1de) ^ m32(v12 * v12))
    v14 = m32((v9 >> 16) + (v7 & 0xffff))
    v15 = m32(m32(v14 * v14) ^ (v14 >> 16) ^ 0xd495038b)
    v16 = m32((v7 >> 16) + (v9 & 0xffff))
    v17 = m32(m32(v16 * v16) ^ (v16 >> 16) ^ 0x0ab24add)
    v18 = m32((v11 & 0xffff) + (v13 & 0xffff))
    v19 = m32(((v18 >> 16) | 0x68547c2e) ^ m32(v18 * v18))
    v20 = m32((v11 >> 16) + (v15 & 0xffff))
    v21 = m32(((v20 >> 16) | 0x7e05e1de) ^ m32(v20 * v20))
    v22 = m32((v13 >> 16) + (v17 & 0xffff))
    v23 = m32(m32(v22 * v22) ^ (v22 >> 16) ^ 0xd495038b)
    v24 = m32((v15 >> 16) + (v17 >> 16))
    v25 = m32(m32(v24 * v24) ^ (v24 >> 16) ^ 0x0ab24add)
    v26 = m32((v19 >> 16) + (v21 & 0xffff))
    v27 = m32(((v26 >> 16) | 0x68547c2e) ^ m32(v26 * v26))
    v28 = m32((v19 & 0xffff) + (v23 & 0xffff))
    v29 = m32(((v28 >> 16) | 0x7e05e1de) ^ m32(v28 * v28))
    v30 = m32((v21 >> 16) + (v25 >> 16))
    v31 = m32(m32(v30 * v30) ^ (v30 >> 16) ^ 0xd495038b)
    v32 = m32((v23 >> 16) + (v25 & 0xffff))
    v33 = m32(m32(v32 * v32) ^ (v32 >> 16) ^ 0x0ab24add)
    # v34/v37/v38/v41 are 32-bit adds (mod 2^32); v33<<16 / v29<<16 are 32-bit shifts
    v34 = m32(v29 + v27)
    v35 = v34 * v34
    v36 = m32((v35 >> 32) ^ m32(v35) ^ 0x5b7198c7)
    v37 = m32(v33 + v31)
    v38 = m32(((v31 & 0xffff) | ((v33 << 16) & 0xffffffff)) + ((v27 & 0xffff) | ((v29 << 16) & 0xffffffff)))
    v39 = v38 * v38
    v40 = m32((v39 >> 32) ^ m32(v39) ^ 0xeb5de22c)
    v41 = m32(((v33 & 0xffff0000) | (v31 >> 16)) + ((v29 & 0xffff0000) | (v27 & 0xffff)))
    v42 = v41 * v41
    v43 = m32((v42 >> 32) ^ m32(v42) ^ 0x0f8aa8fa)
    v44 = v37 * v37
    v45 = m32((v44 >> 32) ^ m32(v44) ^ 0xf6e1bb3f)
    o = [
        f[0] ^ (v36 & 0xffff),
        f[1] ^ ((v36 >> 16) & 0xffff),
        f[2] ^ (v40 & 0xffff),
        f[3] ^ ((v40 >> 16) & 0xffff),
        f[4] ^ (v43 & 0xffff),
        f[5] ^ ((v43 >> 16) & 0xffff),
        f[6] ^ (v45 & 0xffff),
        f[7] ^ ((v45 >> 16) & 0xffff),
    ]
    return struct.pack("<8H", *o)

def pairswap(b: bytes) -> bytes:
    out = bytearray(b)
    for i in range(0, 16, 2):
        out[i], out[i + 1] = b[i + 1], b[i]
    return bytes(out)

def ecb_enc(key: bytes, block: bytes) -> bytes:
    c = Cipher(algorithms.AES(key), modes.ECB()).encryptor()
    return c.update(block) + c.finalize()

def cbc_dec(key: bytes, iv: bytes, data: bytes) -> bytes:
    d = Cipher(algorithms.AES(key), modes.CBC(iv)).decryptor()
    return d.update(data) + d.finalize()

def cbc_enc(key: bytes, iv: bytes, data: bytes) -> bytes:
    c = Cipher(algorithms.AES(key), modes.CBC(iv)).encryptor()
    return c.update(data) + c.finalize()

def chunk(tag: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", len(payload) + 8) + tag + payload

def pageidx_pack(v: int) -> int:
    return ((v << 36) & 0xff0000000000) | ((v & 0xf) << 52) | \
           (((v >> 12) & 0xff) << 32) | (((v >> 20) & 0xff) << 24) | ((v >> 12) & 0xf0000)

def page_key(app_key: bytes, rec: bytes, pageidx: int) -> bytes:
    packed = struct.pack("<Q", pageidx_pack(pageidx))
    t1 = ecb_enc(app_key, rec[8:16] + packed)
    t2 = ecb_enc(app_key, rec[0:16])
    t3 = ecb_enc(app_key, packed + rec[0:8])
    s1 = pairswap(t1)
    s2 = bytes(a ^ b for a, b in zip(finish(s1), pairswap(t2)))
    s3 = bytes(a ^ b for a, b in zip(finish(s2), pairswap(t3)))
    s4 = finish(s3)
    # final key: pkey = pairswap(s4)
    return pairswap(s4)

def main():
    out = sys.argv[1]
    cred = bytes.fromhex(sys.argv[2]) if len(sys.argv) > 2 else bytes(range(16))
    assert len(cred) == 16
    os.makedirs(out + "/Test.app/SC_Info", exist_ok=True)

    app_key = bytes(range(0x20, 0x30))
    iviv = bytes(range(0x40, 0x50))

    # ---- sinf ----
    priv_plain = bytearray(0x1c0)
    priv_plain[0:4] = TAG("itun")
    priv_plain[0x14:0x18] = TAG("key ")
    priv_plain[0x18:0x28] = app_key
    priv_plain[0x2c:0x30] = TAG("iviv")
    priv_key = bytes(b ^ 0x30 for b in cred)
    name_pay = b"Test"
    priv_iv = __import__("hashlib").md5(name_pay + iviv[:16]).digest()
    priv_enc = cbc_enc(priv_key, priv_iv, bytes(priv_plain))

    name_chunk = chunk(TAG("name"), name_pay)
    schi = chunk(TAG("schi"), name_chunk + chunk(TAG("iviv"), iviv) + chunk(TAG("priv"), bytes(priv_enc)))
    # real bundles: sinf{ frma, schm, schi{...}, sign }; schi is not the first child.
    sinf = chunk(TAG("sinf"), chunk(TAG("frma"), b"\x00" * 4) + chunk(TAG("schm"), b"\x00" * 12) + schi)
    open(out + "/Test.app/SC_Info/Test.sinf", "wb").write(sinf)

    # ---- Mach-O: thin arm64e, cryptid=1, cryptoff=0x2000, cryptsize=0x3000 ----
    cryptoff, cryptsize, npages = 0x2000, 0x3000, 3
    filesize = cryptoff + cryptsize
    macho = bytearray(filesize)
    struct.pack_into("<I", macho, 0, 0xfeedfacf)          # magic
    struct.pack_into("<I", macho, 4, 0x0100000c)          # cputype arm64
    struct.pack_into("<I", macho, 8, 0x80000002)          # cpusubtype arm64e
    struct.pack_into("<I", macho, 12, 2)                  # filetype MH_EXECUTE
    struct.pack_into("<I", macho, 16, 1)                  # ncmds
    struct.pack_into("<I", macho, 20, 0x18)               # sizeofcmds
    off = 0x20
    struct.pack_into("<I", macho, off, 0x2c)              # LC_ENCRYPTION_INFO_64
    struct.pack_into("<I", macho, off + 4, 0x18)          # cmdsize
    struct.pack_into("<I", macho, off + 8, cryptoff)
    struct.pack_into("<I", macho, off + 12, cryptsize)
    struct.pack_into("<I", macho, off + 16, 1)            # cryptid
    # plaintext pages: recognizable pattern
    plain_pages = []
    for p in range(npages):
        pg = bytearray(0x1000)
        for i in range(0x1000):
            pg[i] = (p * 0x10 + i // 0x100 + i) & 0xff
        plain_pages.append(bytes(pg))
        struct.pack_into("<Q", macho, cryptoff + p * 0x1000, 0)  # placeholder

    # ---- supf v5 ----
    base_page = (cryptoff + 0) >> 12
    recs = b""
    ct_pages = []
    for p in range(npages):
        km = bytes((p + 1) * 0x11 + i for i in range(16))
        iv = bytes((p + 2) * 0x22 + i for i in range(16))
        recs += km + iv
        pkey = page_key(app_key, km + iv, base_page + p)
        ct = cbc_enc(pkey, iv, plain_pages[p])
        ct_pages.append(ct)
        struct.pack_into("<" + "I" * 1024, macho, cryptoff + p * 0x1000,
                         *struct.unpack("<" + "I" * 1024, ct))
    hdrlen = 0xc
    # record body = cputype(4) + cpusubtype(4) + npage_recs(4) + npages*32; rlen = body length
    rec = struct.pack(">I", hdrlen + npages * 32) + struct.pack(">I", 0x0100000c) \
        + struct.pack(">I", 0x80000002) + struct.pack(">I", npages) + recs
    supf = bytes([5]) + b"507" + b"\x00" * 4 + struct.pack(">I", 1) + rec
    open(out + "/Test.app/SC_Info/Test.v5.supf", "wb").write(supf)

    open(out + "/Test.app/Test", "wb").write(bytes(macho))
    # expected plaintext for verification
    open(out + "/expected.bin", "wb").write(b"".join(plain_pages))
    print(f"fixture at {out}/Test.app (cred={cred.hex()}, app_key={app_key.hex()})")

if __name__ == "__main__":
    main()