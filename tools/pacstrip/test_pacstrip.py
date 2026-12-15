#!/usr/bin/env python3
"""Self-contained unit tests for tools/pacstrip/pacstrip.c and fips26.py."""

import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_PACSTRIP = os.path.expanduser("~/redfin27-build/tools/pacstrip")
PACSTRIP = os.environ.get("PACSTRIP") or (
    DEFAULT_PACSTRIP if os.access(DEFAULT_PACSTRIP, os.X_OK) else os.path.join(HERE, "pacstrip")
)
FIPS26 = os.path.join(HERE, "fips26.py")

NOP = 0xD503201F


def run_word(*words):
    args = [PACSTRIP, "word"] + [f"{w:08x}" for w in words]
    out = subprocess.check_output(args, text=True)
    results = []
    for line in out.strip().splitlines():
        parts = line.split(None, 2)
        src = int(parts[0], 16)
        if parts[1] == "-":
            results.append((src, None, "-"))
        elif parts[1] == "left":
            results.append((src, "left", parts[2]))
        else:
            results.append((src, int(parts[1], 16), parts[2]))
    return results


def build_code_signature(payload: bytes, page_shift: int = 12) -> bytes:
    """Build a minimal SuperBlob + SHA-256 CodeDirectory covering `payload`."""
    page_size = 1 << page_shift
    code_limit = len(payload)
    n_slots = (code_limit + page_size - 1) // page_size
    ident = b"com.apple.test\x00"

    # CodeDirectory header (version 0x20400, 88 bytes before ident)
    cd_hdr_size = 88
    ident_off = cd_hdr_size
    hash_off = (ident_off + len(ident) + 15) & ~15
    hashes = bytearray()
    for i in range(n_slots):
        start = i * page_size
        end = min(start + page_size, code_limit)
        hashes += hashlib.sha256(payload[start:end]).digest()

    cd_len = hash_off + len(hashes)
    cd = bytearray(cd_len)
    struct.pack_into(
        ">IIIIIIIIIBBBBIIIIQ",
        cd,
        0,
        0xFADE0C02,  # magic: CSMAGIC_CODEDIRECTORY
        cd_len,      # length
        0x00020400,  # version
        0x00000002,  # flags: CS_ADHOC
        hash_off,    # hashOffset
        ident_off,   # identOffset
        0,           # nSpecialSlots
        n_slots,     # nCodeSlots
        code_limit,  # codeLimit (32-bit)
        32,          # hashSize (SHA-256)
        2,           # hashType (CS_HASHTYPE_SHA256)
        0,           # platform
        page_shift,  # pageSize (log2)
        0,           # spare2
        0,           # scatterOffset
        0,           # teamOffset
        0,           # spare3
        code_limit,  # codeLimit64
    )
    cd[ident_off : ident_off + len(ident)] = ident
    cd[hash_off : hash_off + len(hashes)] = hashes

    # SuperBlob header (12 bytes) + 1 BlobIndex (8 bytes) = 20 bytes
    sb_len = 20 + len(cd)
    sb = struct.pack(">IIIII", 0xFADE0CC0, sb_len, 1, 0, 20) + bytes(cd)
    return sb


def verify_code_signature(data: bytes, sig_off: int, sig_size: int) -> int:
    """Verify every SHA-256 page hash in the CodeDirectory; return slot count."""
    sb = data[sig_off : sig_off + sig_size]
    magic, _length, count = struct.unpack_from(">III", sb, 0)
    assert magic == 0xFADE0CC0, f"bad SuperBlob magic {magic:#x}"
    verified = 0
    for k in range(count):
        _btype, boff = struct.unpack_from(">II", sb, 12 + 8 * k)
        cd = sb[boff:]
        cmagic, _clen, ver, _flags, hoff, _ioff, _nspec, nslots, limit32 = struct.unpack_from(
            ">IIIIIIIII", cd, 0
        )
        if cmagic != 0xFADE0C02:
            continue
        hsize, htype, _plat, pshift = struct.unpack_from(">BBBB", cd, 36)
        assert htype == 2 and hsize == 32
        limit = limit32
        if ver >= 0x20300:
            limit64 = struct.unpack_from(">Q", cd, 56)[0]
            if limit64:
                limit = limit64
        ps = 1 << pshift
        for i in range(nslots):
            start = i * ps
            end = min(start + ps, limit)
            expected = hashlib.sha256(data[start:end]).digest()
            actual = cd[hoff + i * hsize : hoff + (i + 1) * hsize]
            assert actual == expected, f"page {i} hash mismatch"
            verified += 1
    assert verified > 0, "no CodeDirectory slots verified"
    return verified


class TestPacstripEncodings(unittest.TestCase):
    def test_pac_branches_and_returns(self):
        cases = [
            # RETAA / RETAB -> RET
            (0xD65F0BFF, 0xD65F03C0),
            (0xD65F0FFF, 0xD65F03C0),
            # BRAA x16, x17 / BRAB x8, sp -> BR x16 / BR x8
            (0xD71F0A11, 0xD61F0200),
            (0xD71F0D1F, 0xD61F0100),
            # BLRAA x16, x17 / BLRAB x9, x10 -> BLR x16 / BLR x9
            (0xD73F0A11, 0xD63F0200),
            (0xD73F0D2A, 0xD63F0120),
            # BRAAZ x16 / BRABZ x8 -> BR x16 / BR x8
            (0xD61F0A1F, 0xD61F0200),
            (0xD61F0D1F, 0xD61F0100),
            # BLRAAZ x16 / BLRABZ x9 -> BLR x16 / BLR x9
            (0xD63F0A1F, 0xD63F0200),
            (0xD63F0D3F, 0xD63F0120),
        ]
        res = run_word(*[c[0] for c in cases])
        for (src, exp), (r_src, r_out, _desc) in zip(cases, res):
            self.assertEqual(r_src, src)
            self.assertEqual(r_out, exp, f"word {src:#010x}: got {r_out}, want {exp:#010x}")

    def test_pac_register_forms_and_pacga(self):
        cases = [
            # PACIA x0, x1 .. AUTDB x0, sp -> NOP
            (0xDAC10020, NOP),  # pacia x0, x1
            (0xDAC10420, NOP),  # pacib x0, x1
            (0xDAC10820, NOP),  # pacda x0, x1
            (0xDAC10C20, NOP),  # pacdb x0, x1
            (0xDAC11020, NOP),  # autia x0, x1
            (0xDAC11420, NOP),  # autib x0, x1
            (0xDAC11820, NOP),  # autda x0, x1
            (0xDAC11FE0, NOP),  # autdb x0, sp
            # PACIZA..AUTDZB (Rn=31) -> NOP
            (0xDAC123E0, NOP),  # paciza x0
            (0xDAC127E1, NOP),  # pacizb x1
            (0xDAC12BE2, NOP),  # pacdza x2
            (0xDAC12FE3, NOP),  # pacdzb x3
            (0xDAC133E4, NOP),  # autiza x4
            (0xDAC137E5, NOP),  # autizb x5
            (0xDAC13BE6, NOP),  # autdza x6
            (0xDAC13FE7, NOP),  # autdzb x7
            # Invalid PACIZA with Rn != 31 -> untouched
            (0xDAC12020, None),
            # XPACI x0 / XPACD x1 -> NOP
            (0xDAC143E0, NOP),
            (0xDAC147E1, NOP),
            # PACGA x0, x1, x2 -> EOR x0, x1, x2
            (0x9AC23020, 0xCA020020),
        ]
        res = run_word(*[c[0] for c in cases])
        for (src, exp), (_r_src, r_out, _desc) in zip(cases, res):
            self.assertEqual(r_out, exp, f"word {src:#010x}: got {r_out}, want {exp}")

    def test_ldraa_ldrab(self):
        cases = [
            # LDRAA x0, [x1, #0] -> LDR x0, [x1, #0]
            (0xF8200420, 0xF9400020),
            # LDRAB x2, [x3, #16] -> LDR x2, [x3, #16]
            (0xF8A02462, 0xF9400862),
            # LDRAA x0, [x1, #4088] -> LDR x0, [x1, #4088]
            (0xF83FF420, 0xF947FC20),
            # LDRAA x0, [x1, #-8] -> LDUR x0, [x1, #-8]
            (0xF87FF420, 0xF85F8020),
            # LDRAB x0, [x1, #-256] -> LDUR x0, [x1, #-256]
            (0xF8FE0420, 0xF8500020),
            # LDRAA x0, [x1, #-264] -> left
            (0xF87DF420, "left"),
            # LDRAA x0, [x1, #8]! -> LDR x0, [x1, #8]!
            (0xF8201C20, 0xF8408C20),
            # LDRAB x0, [x1, #-256]! -> LDR x0, [x1, #-256]!
            (0xF8FE0C20, 0xF8500C20),
            # LDRAA x0, [x1, #248]! -> LDR x0, [x1, #248]!
            (0xF821FC20, 0xF84F8C20),
            # LDRAA x0, [x1, #256]! -> left
            (0xF8220C20, "left"),
            # LDRAA x0, [x1, #-264]! -> left
            (0xF87DFC20, "left"),
        ]
        res = run_word(*[c[0] for c in cases])
        for (src, exp), (_r_src, r_out, _desc) in zip(cases, res):
            self.assertEqual(r_out, exp, f"word {src:#010x}: got {r_out}, want {exp}")

    def test_lrcpc_and_lrcpc2(self):
        cases = [
            # FEAT_LRCPC: LDAPR{B,H,W,X} -> ARMv8.0 LDAR{B,H,W,X}
            (0x38BFC020, 0x08DFFC20),  # ldaprb w0, [x1] -> ldarb w0, [x1]
            (0x78BFC062, 0x48DFFC62),  # ldaprh w2, [x3] -> ldarh w2, [x3]
            (0xB8BFC0A4, 0x88DFFCA4),  # ldapr  w4, [x5] -> ldar  w4, [x5]
            (0xF8BFC0E6, 0xC8DFFCE6),  # ldapr  x6, [x7] -> ldar  x6, [x7]
            (0xF8BFC3E8, 0xC8DFFFE8),  # ldapr  x8, [sp] -> ldar  x8, [sp]
            # FEAT_LRCPC2: LDAPUR{B,H,W,X} #0 -> ARMv8.0 LDAR{B,H,W,X}
            (0x19400020, 0x08DFFC20),  # ldapurb w0, [x1, #0] -> ldarb w0, [x1]
            (0x59400062, 0x48DFFC62),  # ldapurh w2, [x3, #0] -> ldarh w2, [x3]
            (0x994000A4, 0x88DFFCA4),  # ldapur  w4, [x5, #0] -> ldar  w4, [x5]
            (0xD94000E6, 0xC8DFFCE6),  # ldapur  x6, [x7, #0] -> ldar  x6, [x7]
            # FEAT_LRCPC2: STLUR{B,H,W,X} #0 -> ARMv8.0 STLR{B,H,W,X}
            (0x19000020, 0x089FFC20),  # stlurb w0, [x1, #0] -> stlrb w0, [x1]
            (0x59000062, 0x489FFC62),  # stlurh w2, [x3, #0] -> stlrh w2, [x3]
            (0x990000A4, 0x889FFCA4),  # stlur  w4, [x5, #0] -> stlr  w4, [x5]
            (0xD90000E6, 0xC89FFCE6),  # stlur  x6, [x7, #0] -> stlr  x6, [x7]
            # Non-zero offsets and sign-extending LDAPURS* -> left
            (0xD94080E6, "left"),      # ldapur x6, [x7, #8]
            (0xD90080E6, "left"),      # stlur  x6, [x7, #8]
            (0x19800020, "left"),      # ldapursb x0, [x1, #0]
            (0x59C00020, "left"),      # ldapursh w0, [x1, #0]
            # ARMv8.0 LDAR/STLR must NOT be rewritten
            (0x08DFFC20, None),
            (0xC8DFFCE6, None),
            (0xC89FFCE6, None),
        ]
        res = run_word(*[c[0] for c in cases])
        for (src, exp), (_r_src, r_out, _desc) in zip(cases, res):
            self.assertEqual(r_out, exp, f"word {src:#010x}: got {r_out}, want {exp}")

    def test_hint_pac_kept(self):
        hints = [
            0xD503237F,  # pacibsp
            0xD50323FF,  # autibsp
            0xD503233F,  # paciasp
            0xD50323BF,  # autiasp
            0xD503211F,  # pacia1716
            0xD50320FF,  # xpaclri
        ]
        res = run_word(*hints)
        for src, (r_src, r_out, desc) in zip(hints, res):
            self.assertEqual(r_src, src)
            self.assertEqual(r_out, src)
            self.assertIn("hint PAC", desc)


class TestMachOAndDSC(unittest.TestCase):
    def test_macho_rewrite_and_resign(self):
        with tempfile.TemporaryDirectory() as tmp:
            in_path = os.path.join(tmp, "test.macho")
            out_path = os.path.join(tmp, "test.stripped")

            text_words = [
                0xD503237F,  # pacibsp (kept)
                0xD71F0A11,  # braa x16, x17 -> br x16
                0xDAC10020,  # pacia x0, x1 -> nop
                0xF8BFC0E6,  # ldapr x6, [x7] -> ldar x6, [x7]
                0xD94000E6,  # ldapur x6, [x7, #0] -> ldar x6, [x7]
                0xD65F0FFF,  # retab -> ret
            ]
            expected_text = [
                0xD503237F,
                0xD61F0200,
                NOP,
                0xC8DFFCE6,
                0xC8DFFCE6,
                0xD65F03C0,
            ]
            text_env_words = [
                0xF8BFC3E8,  # ldapr x8, [sp] -> ldar x8, [sp]
                0xD65F0BFF,  # retaa -> ret
            ]
            expected_text_env = [
                0xC8DFFFE8,
                0xD65F03C0,
            ]
            data_words = [0xD65F0FFF, 0xF8BFC0E6]  # must NOT be touched

            # Layout:
            # 0x0000..0x0fff: Mach-O header + load commands
            # 0x1000..0x1fff: __TEXT,__text + __TEXT,text_env
            # 0x2000..0x2fff: __DATA,__data
            # 0x3000..      : LC_CODE_SIGNATURE
            text_off = 0x1000
            text_env_off = 0x1100
            data_off = 0x2000
            sig_off = 0x3000

            sec_text = struct.pack(
                "<16s16sQQIIIIIIII",
                b"__text".ljust(16, b"\x00"),
                b"__TEXT".ljust(16, b"\x00"),
                0x100001000,
                len(text_words) * 4,
                text_off,
                2,
                0,
                0,
                0x80000000,  # S_ATTR_PURE_INSTRUCTIONS
                0,
                0,
                0,
            )
            sec_text_env = struct.pack(
                "<16s16sQQIIIIIIII",
                b"text_env".ljust(16, b"\x00"),
                b"__TEXT".ljust(16, b"\x00"),
                0x100001100,
                len(text_env_words) * 4,
                text_env_off,
                2,
                0,
                0,
                0,  # flags == 0, named text_env in executable segment
                0,
                0,
                0,
            )
            seg_text = struct.pack(
                "<II16sQQQQIIII",
                0x19,  # LC_SEGMENT_64
                72 + 2 * 80,
                b"__TEXT".ljust(16, b"\x00"),
                0x100000000,
                0x2000,
                0,
                0x2000,
                5,  # maxprot RX
                5,  # initprot RX
                2,  # nsects
                0,
            ) + sec_text + sec_text_env

            sec_data = struct.pack(
                "<16s16sQQIIIIIIII",
                b"__data".ljust(16, b"\x00"),
                b"__DATA".ljust(16, b"\x00"),
                0x100002000,
                len(data_words) * 4,
                data_off,
                2,
                0,
                0,
                0,
                0,
                0,
                0,
            )
            seg_data = struct.pack(
                "<II16sQQQQIIII",
                0x19,
                72 + 80,
                b"__DATA".ljust(16, b"\x00"),
                0x100002000,
                0x1000,
                data_off,
                0x1000,
                3,  # RW
                3,  # RW
                1,
                0,
            ) + sec_data

            # Placeholder LC_CODE_SIGNATURE (size filled after building signature)
            body = bytearray(sig_off)
            for i, w in enumerate(text_words):
                struct.pack_into("<I", body, text_off + 4 * i, w)
            for i, w in enumerate(text_env_words):
                struct.pack_into("<I", body, text_env_off + 4 * i, w)
            for i, w in enumerate(data_words):
                struct.pack_into("<I", body, data_off + 4 * i, w)

            # Build sig once with dummy sigsize to get exact sigsize, then patch header and rebuild sig
            dummy_sig = build_code_signature(bytes(body))
            lc_sig = struct.pack("<IIII", 0x1D, 16, sig_off, len(dummy_sig))
            cmds = seg_text + seg_data + lc_sig
            mh = struct.pack(
                "<IIIIIIII",
                0xFEEDFACF,  # MH_MAGIC_64
                0x0100000C,  # CPU_TYPE_ARM64
                0x80000002,  # CPU_SUBTYPE_ARM64E | PTRAUTH_ABI
                2,           # MH_EXECUTE
                3,           # ncmds
                len(cmds),   # sizeofcmds
                0,
                0,
            )
            body[0 : len(mh) + len(cmds)] = mh + cmds
            sig = build_code_signature(bytes(body))
            assert len(sig) == len(dummy_sig)
            with open(in_path, "wb") as f:
                f.write(body + sig)

            subprocess.check_call([PACSTRIP, "macho", in_path, out_path], stdout=subprocess.DEVNULL)

            with open(out_path, "rb") as f:
                out_data = f.read()

            got_text = list(struct.unpack_from(f"<{len(text_words)}I", out_data, text_off))
            got_env = list(struct.unpack_from(f"<{len(text_env_words)}I", out_data, text_env_off))
            got_data = list(struct.unpack_from(f"<{len(data_words)}I", out_data, data_off))
            self.assertEqual(got_text, expected_text)
            self.assertEqual(got_env, expected_text_env)
            self.assertEqual(got_data, data_words)

            slots = verify_code_signature(out_data, sig_off, len(sig))
            self.assertEqual(slots, 3)

            census = subprocess.check_output([PACSTRIP, "census", out_path], text=True)
            self.assertIn("           0  total\n\nkept (hint space", census)

    def test_dsc_stub_islands_and_fips26(self):
        with tempfile.TemporaryDirectory() as tmp:
            in_cache = os.path.join(tmp, "dyld_shared_cache_arm64e")
            out_dir = os.path.join(tmp, "out")
            os.makedirs(out_dir)

            # Minimal dyld_v1 cache with 2 mappings:
            # mapping 0: RX TEXT_STUBS (flag 8) at VA 0x180001000, off 0x1000, size 0x1000
            # mapping 1: RW DATA at VA 0x180002000, off 0x2000, size 0x1000 (holds stored HMAC)
            sig_off = 0x3000
            cache = bytearray(sig_off)
            cache[0:16] = b"dyld_v1  arm64e\x00"

            moff = 0x200
            mcnt = 2
            mwsoff = 0x280
            mwscnt = 2

            struct.pack_into("<II", cache, 0x10, moff, mcnt)
            struct.pack_into("<II", cache, 0x138, mwsoff, mwscnt)

            # mapping entries (32 bytes each): addr, size, off, maxprot, initprot
            struct.pack_into("<QQQII", cache, moff + 0, 0x180001000, 0x1000, 0x1000, 5, 5)
            struct.pack_into("<QQQII", cache, moff + 32, 0x180002000, 0x1000, 0x2000, 3, 3)

            # mapping_and_slide_info entries (56 bytes each): flags at +40
            struct.pack_into("<QQQQQQII", cache, mwsoff + 0, 0x180001000, 0x1000, 0x1000, 0, 0, 8, 5, 5)
            struct.pack_into("<QQQQQQII", cache, mwsoff + 56, 0x180002000, 0x1000, 0x2000, 0, 0, 0, 3, 3)

            # Stub island instructions: braa x16, x17 + ldapr x0, [x1]
            struct.pack_into("<II", cache, 0x1000, 0xD71F0A11, 0xF8BFC020)

            stored_hmac = bytes.fromhex("11" * 32)
            computed_hmac = bytes.fromhex("22" * 32)
            cache[0x2100 : 0x2120] = stored_hmac

            # Put signature offset/size into cache header (+0x28, +0x30)
            dummy_sig = build_code_signature(bytes(cache))
            struct.pack_into("<QQ", cache, 0x28, sig_off, len(dummy_sig))
            sig = build_code_signature(bytes(cache))
            assert len(sig) == len(dummy_sig)
            with open(in_cache, "wb") as f:
                f.write(cache + sig)

            subprocess.check_call(
                [PACSTRIP, "cache", out_dir, in_cache],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            out_cache = os.path.join(out_dir, "dyld_shared_cache_arm64e")
            with open(out_cache, "rb") as f:
                out_data = f.read()

            w0, w1 = struct.unpack_from("<II", out_data, 0x1000)
            self.assertEqual(w0, 0xD61F0200)  # br x16
            self.assertEqual(w1, 0xC8DFFC20)  # ldar x0, [x1]
            verify_code_signature(out_data, sig_off, len(sig))

            # Now test fips26.py replacing stored_hmac -> computed_hmac and resigning
            env = os.environ.copy()
            env["PACSTRIP"] = PACSTRIP
            subprocess.check_call(
                [sys.executable, FIPS26, out_dir, stored_hmac.hex(), computed_hmac.hex()],
                env=env,
                stdout=subprocess.DEVNULL,
            )
            with open(out_cache, "rb") as f:
                out_data2 = f.read()
            self.assertEqual(out_data2[0x2100 : 0x2120], computed_hmac)
            verify_code_signature(out_data2, sig_off, len(sig))


if __name__ == "__main__":
    unittest.main()
