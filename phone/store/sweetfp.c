/*
 * sweetfpdecrypt — App Store FairPlay binary decryptor for ios27-redfin.
 *
 * Port of the iOS 16 redfin `sweetfpdecrypt`, recreated from the staged arm64
 * binary ($P/usr13-fp/private/var/local/bin/sweetfpdecrypt) function by
 * function. Decrypts App Store downloads whose Mach-O carries
 * LC_ENCRYPTION_INFO_64 with cryptid=1:
 *
 *   SC_Info/<Name>.sinf | <Name>.v4.sinf   chunk tree sinf{schi{name,iviv,priv}}
 *   SC_Info/<Name>.supf | <Name>.v5.supf   per-arch page records
 *
 * credential16.bin (or any 16-byte file, e.g. the owner's fairplay.key) is the
 * FairPlay account key:
 *   priv blob (448 B, or 432 B + 8 zero pad) AES-128-CBC decrypt:
 *     key = cred[0:16] ^ 0x30 x 16
 *     iv  = MD5(iviv_payload || cred[0:16])
 *   plaintext: "itun" @0x00, "key " @0x14, app key @0x18 (16 B), "iviv" @0x2c
 *
 * Each Mach-O page (cryptsize/4096) is decrypted in place with AES-128-CBC:
 *   supf holds one 32-byte record per page: [0:16] key material, [16:32] CBC IV
 *   per-page key = finish-chain over three AES-ECB blocks of the app key:
 *     t1 = ECB(app_key, rec[8:16]  || pageidx_u64)
 *     t2 = ECB(app_key, rec[0:16])
 *     t3 = ECB(app_key, pageidx_u64 || rec[0:8])
 *     s1 = pairswap(t1); s2 = finish(s1) ^ pairswap(t2);
 *     s3 = finish(s2) ^ pairswap(t3); s4 = finish(s3)
 *     page key = s4 with byte pairs (1,2),(5,6),(9,10),(13,14) exchanged
 *   pageidx_u64 packs the absolute page number ((cryptoff+slice_off)/4096 + p)
 *   into bits 52-55, 36-43, 32-39, 24-31, 16-19.
 * After all pages of a slice, the cryptid u32 in the Mach-O is zeroed and
 * every CodeDirectory (SHA-1 / SHA-256) in LC_CODE_SIGNATURE has its page
 * hashes recomputed in-place (preserving ident, teamID, XML + DER
 * entitlements, and special slots) so XNU keeps CS_VALID on exec and
 * containermanagerd / securityd accept the process natively.
 *
 * Usage: sweetfpdecrypt <credential16.bin> <bundle-dir>
 * Walks <bundle-dir> recursively; every SC_Info dir it meets decrypts the
 * sibling Mach-O of each .supf/.v5.supf entry. Prints
 *   decrypted-binaries=%d pages=%ld rehashed=%d errors=%d
 * and exits 1 if any bundle failed.
 *
 * Crypto is embedded (AES-128, MD5, SHA-1, SHA-256): the iOS 27.3 SDK has
 * no CommonCrypto headers, and the output is identical to CommonCrypto's.
 * Owner keys (cred.bin / fairplay.key) never live in git.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint8_t *g_cred;     /* 16-byte FairPlay credential */
static uint32_t g_count;    /* inspected/processed binaries */
static uint64_t g_pages;    /* decrypted pages */
static uint32_t g_rehashed; /* binaries with CodeDirectory page hashes updated */
static uint32_t g_err;

#define MAXNAMES 64
#define NAMELEN  0x100
#define PATHBUF  4608  /* walk() path[4096] + NAMELEN + slack */
#define MAXSLICES 16

static uint32_t ld32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t ld64be(const uint8_t *p) {
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) | ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32)
         | ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) | ((uint64_t)p[6] << 8) | p[7];
}
#define BE32(p) __builtin_bswap32(ld32(p))

/* ------------------------------------------------------------------ MD5 */

typedef struct { uint32_t state[4]; uint64_t bits; uint8_t buf[64]; size_t buflen; } md5_ctx;

static const uint32_t MD5_K[64] = {
    0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
    0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
    0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
    0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
    0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
    0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
    0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
    0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391
};
static const uint8_t MD5_S[64] = {
    7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
    5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
    4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
    6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
};

static void md5_block(md5_ctx *c, const uint8_t *b) {
    uint32_t m[16];
    for (int i = 0; i < 16; i++) m[i] = ld32(b + i * 4);
    uint32_t a = c->state[0], bb = c->state[1], cc = c->state[2], d = c->state[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f, g;
        if (i < 16)      { f = (bb & cc) | (~bb & d); g = i; }
        else if (i < 32) { f = (d & bb) | (~d & cc); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = bb ^ cc ^ d;          g = (3 * i + 5) & 15; }
        else             { f = cc ^ (bb | (~d));     g = (7 * i) & 15; }
        uint32_t tmp = d;
        d = cc; cc = bb;
        bb += ((a + f + MD5_K[i] + m[g]) << MD5_S[i]) | ((a + f + MD5_K[i] + m[g]) >> (32 - MD5_S[i]));
        a = tmp;
    }
    c->state[0] += a; c->state[1] += bb; c->state[2] += cc; c->state[3] += d;
}

static void md5_init(md5_ctx *c) {
    c->state[0] = 0x67452301; c->state[1] = 0xefcdab89;
    c->state[2] = 0x98badcfe; c->state[3] = 0x10325476;
    c->bits = 0; c->buflen = 0;
}

static void md5_update(md5_ctx *c, const uint8_t *data, size_t len) {
    c->bits += (uint64_t)len * 8;
    while (len > 0) {
        size_t take = 64 - c->buflen;
        if (take > len) take = len;
        memcpy(c->buf + c->buflen, data, take);
        c->buflen += take; data += take; len -= take;
        if (c->buflen == 64) { md5_block(c, c->buf); c->buflen = 0; }
    }
}

static void md5_final(md5_ctx *c, uint8_t out[16]) {
    uint64_t bits = c->bits;
    c->buf[c->buflen++] = 0x80;
    if (c->buflen > 56) {
        while (c->buflen < 64) c->buf[c->buflen++] = 0;
        md5_block(c, c->buf);
        c->buflen = 0;
    }
    while (c->buflen < 56) c->buf[c->buflen++] = 0;
    for (int i = 0; i < 8; i++) c->buf[56 + i] = (uint8_t)(bits >> (8 * i));
    md5_block(c, c->buf);
    for (int i = 0; i < 4; i++) {
        uint32_t v = c->state[i];
        out[i * 4] = v; out[i * 4 + 1] = v >> 8; out[i * 4 + 2] = v >> 16; out[i * 4 + 3] = v >> 24;
    }
}

static void md5(const uint8_t *data, size_t len, uint8_t out[16]) {
    md5_ctx c;
    md5_init(&c);
    md5_update(&c, data, len);
    md5_final(&c, out);
}

/* ------------------------------------------------------------------ SHA-1 */

static uint32_t rol32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
static uint32_t ror32(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }

static void sha1_block(uint32_t st[5], const uint8_t b[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = BE32(b + i * 4);
    for (int i = 16; i < 80; i++) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = st[0], bb = st[1], cc = st[2], d = st[3], e = st[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (bb & cc) | ((~bb) & d);             k = 0x5a827999u; }
        else if (i < 40) { f = bb ^ cc ^ d;                         k = 0x6ed9eba1u; }
        else if (i < 60) { f = (bb & cc) | (bb & d) | (cc & d);     k = 0x8f1bbcdcu; }
        else             { f = bb ^ cc ^ d;                         k = 0xca62c1d6u; }
        uint32_t t = rol32(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol32(bb, 30); bb = a; a = t;
    }
    st[0] += a; st[1] += bb; st[2] += cc; st[3] += d; st[4] += e;
}

static void sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    uint32_t st[5] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u };
    uint64_t bits = (uint64_t)len * 8;
    while (len >= 64) { sha1_block(st, data); data += 64; len -= 64; }
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    if (len) memcpy(tail, data, len);
    tail[len] = 0x80;
    size_t nblk = (len + 1 + 8 > 64) ? 2 : 1;
    size_t loff = nblk * 64 - 8;
    for (int i = 0; i < 8; i++) tail[loff + i] = (uint8_t)(bits >> (56 - 8 * i));
    for (size_t i = 0; i < nblk; i++) sha1_block(st, tail + i * 64);
    for (int i = 0; i < 5; i++) {
        out[i * 4 + 0] = (uint8_t)(st[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(st[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(st[i] >> 8);
        out[i * 4 + 3] = (uint8_t)st[i];
    }
}

/* ------------------------------------------------------------------ SHA-256 */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static void sha256_block(uint32_t st[8], const uint8_t b[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = BE32(b + i * 4);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], bb = st[1], cc = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t maj = (a & bb) ^ (a & cc) ^ (bb & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = bb; bb = a; a = t1 + t2;
    }
    st[0] += a; st[1] += bb; st[2] += cc; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

static void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    uint32_t st[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    uint64_t bits = (uint64_t)len * 8;
    while (len >= 64) { sha256_block(st, data); data += 64; len -= 64; }
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    if (len) memcpy(tail, data, len);
    tail[len] = 0x80;
    size_t nblk = (len + 1 + 8 > 64) ? 2 : 1;
    size_t loff = nblk * 64 - 8;
    for (int i = 0; i < 8; i++) tail[loff + i] = (uint8_t)(bits >> (56 - 8 * i));
    for (size_t i = 0; i < nblk; i++) sha256_block(st, tail + i * 64);
    for (int i = 0; i < 8; i++) {
        out[i * 4 + 0] = (uint8_t)(st[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(st[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(st[i] >> 8);
        out[i * 4 + 3] = (uint8_t)st[i];
    }
}

static int cd_hash_page(uint8_t htype, uint8_t hsize, const uint8_t *data, size_t len, uint8_t out[32]) {
    if (htype == 1 && hsize == 20) {
        sha1(data, len, out);
        return 0;
    }
    if ((htype == 2 && hsize == 32) || (htype == 3 && hsize == 20)) {
        uint8_t tmp[32];
        sha256(data, len, tmp);
        memcpy(out, tmp, hsize);
        return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------ AES-128 */

static uint8_t sbox[256], inv_sbox[256];
static int aes_init_done = 0;

static uint8_t rotl8(uint8_t v, int n) { return (uint8_t)((v << n) | (v >> (8 - n))); }

static void aes_init(void) {
    if (aes_init_done) return;
    uint8_t logt[256], alog[256];
    uint8_t x = 1;
    for (int i = 0; i < 255; i++) {
        alog[i] = x;
        logt[x] = (uint8_t)i;
        uint8_t hi = x & 0x80;
        uint8_t x2 = (uint8_t)((x << 1) ^ (hi ? 0x1b : 0));
        x = (uint8_t)(x ^ x2); /* x *= 3 in GF(2^8), poly 0x11b */
    }
    alog[255] = alog[0]; /* generator has order 255: alog[255] == alog[0] == 1,
                          * so ginv(1) = alog[255 - logt[1]] = alog[255] = 1. */
    for (int i = 0; i < 256; i++) {
        uint8_t inv = i ? alog[255 - logt[i]] : 0;
        uint8_t r = inv ^ rotl8(inv, 1) ^ rotl8(inv, 2) ^ rotl8(inv, 3) ^ rotl8(inv, 4);
        sbox[i] = (uint8_t)(r ^ 0x63);
    }
    for (int i = 0; i < 256; i++) inv_sbox[sbox[i]] = (uint8_t)i;
    aes_init_done = 1;
}

typedef struct { uint8_t rk[176]; } aes128_key;

static uint8_t xtime(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }

static uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) r ^= a;
        uint8_t hi = a & 0x80;
        a = (uint8_t)(a << 1);
        if (hi) a ^= 0x1b;
        b >>= 1;
    }
    return r;
}

static void aes128_expand(const uint8_t *key, aes128_key *k) {
    aes_init();
    uint8_t *rk = k->rk;
    memcpy(rk, key, 16);
    uint8_t rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, rk + i - 4, 4);
        if (i % 16 == 0) {
            uint8_t tmp = t[0];
            t[0] = sbox[t[1]] ^ rcon;
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[tmp];
            rcon = (uint8_t)((rcon << 1) ^ ((rcon & 0x80) ? 0x1b : 0));
        } else if (i % 16 == 0) { /* unreachable */ }
        rk[i] = rk[i - 16] ^ t[0];
        rk[i + 1] = rk[i - 15] ^ t[1];
        rk[i + 2] = rk[i - 14] ^ t[2];
        rk[i + 3] = rk[i - 13] ^ t[3];
    }
}

static void aes_enc_block(const aes128_key *k, uint8_t s[16]) {
    const uint8_t *rk = k->rk;
    for (int i = 0; i < 16; i++) s[i] ^= rk[i];
    for (int round = 1; round <= 10; round++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = sbox[s[i]];
        /* ShiftRows */
        s[0] = t[0]; s[1] = t[5]; s[2] = t[10]; s[3] = t[15];
        s[4] = t[4]; s[5] = t[9]; s[6] = t[14]; s[7] = t[3];
        s[8] = t[8]; s[9] = t[13]; s[10] = t[2]; s[11] = t[7];
        s[12] = t[12]; s[13] = t[1]; s[14] = t[6]; s[15] = t[11];
        if (round < 10) {
            /* MixColumns: out = [2a0^3a1^a2^a3, a0^2a1^3a2^a3, a0^a1^2a2^3a3, 3a0^a1^a2^2a3] */
            for (int c = 0; c < 4; c++) {
                uint8_t a0 = s[c * 4], a1 = s[c * 4 + 1], a2 = s[c * 4 + 2], a3 = s[c * 4 + 3];
                uint8_t x0 = xtime(a0), x1 = xtime(a1), x2 = xtime(a2), x3 = xtime(a3);
                s[c * 4]     = (uint8_t)(x0 ^ a1 ^ x1 ^ a2 ^ a3);
                s[c * 4 + 1] = (uint8_t)(a0 ^ x1 ^ a2 ^ x2 ^ a3);
                s[c * 4 + 2] = (uint8_t)(a0 ^ a1 ^ x2 ^ a3 ^ x3);
                s[c * 4 + 3] = (uint8_t)(a0 ^ x0 ^ a1 ^ a2 ^ x3);
            }
        }
        for (int i = 0; i < 16; i++) s[i] ^= rk[round * 16 + i];
    }
}

static void aes_dec_block(const aes128_key *k, uint8_t s[16]) {
    const uint8_t *rk = k->rk;
    for (int i = 0; i < 16; i++) s[i] ^= rk[160 + i];
    for (int round = 9; round >= 0; round--) {
        /* InvShiftRows */
        uint8_t t[16];
        t[0] = s[0]; t[1] = s[13]; t[2] = s[10]; t[3] = s[7];
        t[4] = s[4]; t[5] = s[1]; t[6] = s[14]; t[7] = s[11];
        t[8] = s[8]; t[9] = s[5]; t[10] = s[2]; t[11] = s[15];
        t[12] = s[12]; t[13] = s[9]; t[14] = s[6]; t[15] = s[3];
        /* InvSubBytes */
        for (int i = 0; i < 16; i++) t[i] = inv_sbox[t[i]];
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ rk[round * 16 + i];
        if (round > 0) {
            /* InvMixColumns: out = [14a0^11a1^13a2^9a3, 9a0^14a1^11a2^13a3,
                                 13a0^9a1^14a2^11a3, 11a0^13a1^9a2^14a3] */
            for (int c = 0; c < 4; c++) {
                uint8_t a0 = s[c * 4], a1 = s[c * 4 + 1], a2 = s[c * 4 + 2], a3 = s[c * 4 + 3];
                s[c * 4]     = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
                s[c * 4 + 1] = (uint8_t)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
                s[c * 4 + 2] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
                s[c * 4 + 3] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
            }
        }
    }
}

static void aes128_cbc_dec(const uint8_t key[16], const uint8_t iv[16],
                           const uint8_t *data, uint64_t len, uint8_t *out) {
    aes128_key k;
    aes128_expand(key, &k);
    uint8_t prev[16], cur[16];
    memcpy(prev, iv, 16);
    for (uint64_t off = 0; off < len; off += 16) {
        uint8_t blk[16];
        memcpy(cur, data + off, 16); /* ciphertext block, saved before any in-place write */
        memcpy(blk, cur, 16);
        aes_dec_block(&k, blk);
        for (int i = 0; i < 16; i++) out[off + i] = blk[i] ^ prev[i];
        memcpy(prev, cur, 16); /* next block's prev = this ciphertext block */
    }
}

static void aes128_ecb_enc_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    aes128_key k;
    aes128_expand(key, &k);
    memcpy(out, in, 16);
    aes_enc_block(&k, out);
}

/* ------------------------------------------------------------- file helpers */

static uint8_t *readfile(const char *path, uint64_t *size) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0) { close(fd); return NULL; }
    uint64_t n = st.st_size;
    uint8_t *buf = malloc(n ? n : 1);
    if (!buf) { close(fd); return NULL; }
    uint64_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r <= 0) { free(buf); close(fd); return NULL; }
        got += (uint64_t)r;
    }
    close(fd);
    *size = n;
    return buf;
}

static int read_exact(int fd, uint8_t *buf, uint64_t n, uint64_t off) {
    uint64_t got = 0;
    while (got < n) {
        ssize_t r = pread(fd, buf + got, n - got, off + got);
        if (r <= 0) return -1;
        got += (uint64_t)r;
    }
    return 0;
}

static int write_exact(int fd, const uint8_t *buf, uint64_t n, uint64_t off) {
    uint64_t put = 0;
    while (put < n) {
        ssize_t r = pwrite(fd, buf + put, n - put, off + put);
        if (r <= 0) return -1;
        put += (uint64_t)r;
    }
    return 0;
}

/* chunk walk: [len BE32][tag LE32][payload]; len covers payload only. */
static int atom(const uint8_t *buf, uint64_t start, uint64_t end, uint32_t tag,
                uint64_t *data, uint64_t *endp) {
    uint64_t v = start;
    for (;;) {
        uint64_t hdr = v;
        uint64_t d = v + 8;
        if (d > end) return -1;
        uint32_t len = BE32(buf + hdr);
        if (len < 8) return -1;
        v += len;
        if (v > end) return -1;
        if (ld32(buf + hdr + 4) == tag) { *data = d; *endp = v; return 0; }
    }
}

#define TAG(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define TAG_SINF TAG('s', 'i', 'n', 'f')
#define TAG_SCHI TAG('s', 'c', 'h', 'i')
#define TAG_NAME TAG('n', 'a', 'm', 'e')
#define TAG_IVIV TAG('i', 'v', 'i', 'v')
#define TAG_PRIV TAG('p', 'r', 'i', 'v')
#define TAG_ITUN TAG('i', 't', 'u', 'n')
#define TAG_KEY  TAG('k', 'e', 'y', ' ')

/* The 16-byte-state mixing function from the original binary (verified
 * instruction-exact against its disassembly). Input/output are 8 u16 lanes. */
static void finish(const uint8_t in[16], uint8_t out[16]) {
    uint16_t f[8];
    memcpy(f, in, 16);
    uint32_t v1 = f[0];
    uint32_t v2 = f[1] + v1;
    uint32_t v3 = ((v2 >> 16) | 0x68547c2eu) ^ (v2 * v2);
    uint32_t v4 = f[3] + f[2];
    uint32_t v5 = ((v4 >> 16) | 0x7e05e1deu) ^ (v4 * v4);
    uint32_t v6 = f[5] + f[4];
    uint32_t v7 = (v6 * v6) ^ (v6 >> 16) ^ 0xd495038bu;
    uint32_t v8 = f[7] + f[6];
    uint32_t v9 = (v8 * v8) ^ (v8 >> 16) ^ 0x0ab24addu;
    uint32_t v10 = (v3 >> 16) + (uint16_t)v5;
    uint32_t v11 = ((v10 >> 16) | 0x68547c2eu) ^ (v10 * v10);
    uint32_t v12 = (v5 >> 16) + (uint16_t)v3;
    uint32_t v13 = ((v12 >> 16) | 0x7e05e1deu) ^ (v12 * v12);
    uint32_t v14 = (v9 >> 16) + (uint16_t)v7;
    uint32_t v15 = (v14 * v14) ^ (v14 >> 16) ^ 0xd495038bu;
    uint32_t v16 = (v7 >> 16) + (uint16_t)v9;
    uint32_t v17 = (v16 * v16) ^ (v16 >> 16) ^ 0x0ab24addu;
    uint32_t v18 = (v11 & 0xffffu) + (uint16_t)v13;
    uint32_t v19 = ((v18 >> 16) | 0x68547c2eu) ^ (v18 * v18);
    uint32_t v20 = (v11 >> 16) + (uint16_t)v15;
    uint32_t v21 = ((v20 >> 16) | 0x7e05e1deu) ^ (v20 * v20);
    uint32_t v22 = (v13 >> 16) + (uint16_t)v17;
    uint32_t v23 = (v22 * v22) ^ (v22 >> 16) ^ 0xd495038bu;
    uint32_t v24 = (v15 >> 16) + (v17 >> 16);
    uint32_t v25 = (v24 * v24) ^ (v24 >> 16) ^ 0x0ab24addu;
    uint32_t v26 = (v19 >> 16) + (uint16_t)v21;
    uint32_t v27 = ((v26 >> 16) | 0x68547c2eu) ^ (v26 * v26);
    uint32_t v28 = (v19 & 0xffffu) + (uint16_t)v23;
    uint32_t v29 = ((v28 >> 16) | 0x7e05e1deu) ^ (v28 * v28);
    uint32_t v30 = (v21 >> 16) + (v25 >> 16);
    uint32_t v31 = (v30 * v30) ^ (v30 >> 16) ^ 0xd495038bu;
    uint32_t v32 = (v23 >> 16) + (uint16_t)v25;
    uint32_t v33 = (v32 * v32) ^ (v32 >> 16) ^ 0x0ab24addu;
    uint64_t v34 = v29 + v27;
    uint64_t v35 = v34 * v34;
    uint32_t v36 = (uint32_t)(v35 >> 32) ^ ((uint32_t)v35 ^ 0x5b7198c7u);
    uint64_t v37 = v33 + v31;
    /* v34/v37/v38/v41 are 32-bit adds (mod 2^32); squares are umull of the
     * 32-bit values, exact in 64 bits. v33<<16 / v29<<16 are 32-bit shifts.
     * Terms stay uint32 so the sum wraps mod 2^32, then zero-extends. */
    uint64_t v38 = ((v31 & 0xffffu) | (v33 << 16)) + ((v27 & 0xffffu) | (v29 << 16));
    uint64_t v39 = v38 * v38;
    uint32_t v40 = (uint32_t)(v39 >> 32) ^ ((uint32_t)v39 ^ 0xeb5de22cu);
    uint64_t v41 = ((v33 & 0xffff0000u) | (v31 >> 16)) + ((v29 & 0xffff0000u) | (v27 & 0xffffu));
    uint64_t v42 = v41 * v41;
    uint32_t v43 = (uint32_t)(v42 >> 32) ^ ((uint32_t)v42 ^ 0x0f8aa8fau);
    uint64_t v44 = v37 * v37;
    uint32_t v45 = (uint32_t)(v44 >> 32) ^ ((uint32_t)v44 ^ 0xf6e1bb3fu);
    uint16_t o[8];
    o[0] = f[0] ^ (uint16_t)v36;
    o[1] = f[1] ^ (uint16_t)(v36 >> 16);
    o[2] = f[2] ^ (uint16_t)v40;
    o[3] = f[3] ^ (uint16_t)(v40 >> 16);
    o[4] = f[4] ^ (uint16_t)v43;
    o[5] = f[5] ^ (uint16_t)(v43 >> 16);
    o[6] = f[6] ^ (uint16_t)v45;
    o[7] = f[7] ^ (uint16_t)(v45 >> 16);
    memcpy(out, o, 16);
}

/* One Mach-O slice: where its crypt region and LC_CODE_SIGNATURE live. */
struct slice_entry {
    uint64_t slice_off;     /* file offset of the slice (0 for thin) */
    uint64_t slice_size;    /* byte length of the slice */
    uint64_t cryptoff;      /* LC_ENCRYPTION_INFO_64 cryptoff */
    uint64_t cryptsize;
    uint64_t cryptid_off;   /* file offset of the cryptid u32 */
    uint64_t sig_off;       /* slice-relative LC_CODE_SIGNATURE dataoff (0 if none) */
    uint32_t sig_size;      /* LC_CODE_SIGNATURE datasize */
    uint32_t cputype;       /* cpusubtype as the supf record stores it */
    int      needs_decrypt; /* 1 if cryptid == 1 */
    int      needs_rehash;  /* 1 if CodeDirectory page hashes need updating */
};

/* Check whether any CS_CodeDirectory in [slice_off+sig_off, +sig_size) has a
 * mismatched hash on page 0, the page containing cryptid_off, or the first
 * encrypted code page (cryptoff). Large binaries put LC_ENCRYPTION_INFO_64 past
 * offset 0x1000, so checking all three catches every decrypted-but-unrehashed
 * binary in <150 us without touching disk or hashing the full binary on every poll. */
static int codesig_needs_rehash(int fd, uint64_t slice_off, uint64_t slice_size,
                                uint64_t sig_off, uint32_t sig_size,
                                uint64_t cryptid_rel, uint64_t cryptoff) {
    if (sig_off == 0 || sig_size < 0x30 || sig_off + sig_size > slice_size) return 0;
    uint8_t sb_hdr[12];
    if (read_exact(fd, sb_hdr, 12, slice_off + sig_off) != 0) return 0;
    uint32_t magic = BE32(sb_hdr);
    uint32_t nblobs = 0;
    uint32_t raw_boff = 0;
    uint8_t *idx_buf = NULL;
    if (magic == 0xfade0cc0u) {
        nblobs = BE32(sb_hdr + 8);
        if (nblobs == 0 || nblobs > 64 || 12u + nblobs * 8u > sig_size) return 0;
        idx_buf = malloc(nblobs * 8u);
        if (!idx_buf) return 0;
        if (read_exact(fd, idx_buf, nblobs * 8u, slice_off + sig_off + 12) != 0) {
            free(idx_buf);
            return 0;
        }
    } else if (magic == 0xfade0c02u) {
        nblobs = 1;
        raw_boff = 0;
    } else {
        return 0;
    }

    int mismatch = 0;
    for (uint32_t i = 0; i < nblobs && !mismatch; i++) {
        uint32_t boff = idx_buf ? BE32(idx_buf + i * 8u + 4) : raw_boff;
        if ((uint64_t)boff + 0x2c > sig_size) continue;
        uint8_t cd[0x48];
        size_t cd_rd = ((uint64_t)boff + sizeof(cd) <= sig_size) ? sizeof(cd) : 0x2c;
        if (read_exact(fd, cd, cd_rd, slice_off + sig_off + boff) != 0) continue;
        if (BE32(cd) != 0xfade0c02u) continue;
        uint32_t bl = BE32(cd + 4);
        uint32_t ver = BE32(cd + 8);
        uint32_t hoff = BE32(cd + 16);
        uint32_t ncode = BE32(cd + 28);
        uint64_t clen = BE32(cd + 32);
        if (clen == 0 && ver >= 0x20300u && cd_rd >= 0x48) clen = ld64be(cd + 0x40);
        uint8_t hsize = cd[36], htype = cd[37], psize_log = cd[39];
        if (ncode == 0 || psize_log < 12 || psize_log > 16) continue;
        if (hsize != 20 && hsize != 32) continue;
        if ((uint64_t)hoff + (uint64_t)ncode * hsize > bl || (uint64_t)boff + bl > sig_size) continue;
        if (clen == 0 || clen > slice_size) continue;

        uint32_t psize = 1u << psize_log;
        uint32_t probe_pages[3] = {
            0u,
            (uint32_t)(cryptid_rel >> psize_log),
            (uint32_t)(cryptoff >> psize_log),
        };
        uint8_t *pbuf = malloc(psize);
        if (!pbuf) continue;
        for (int k = 0; k < 3 && !mismatch; k++) {
            uint32_t p = probe_pages[k];
            if (p >= ncode) continue;
            if (k > 0 && (p == probe_pages[0] || (k == 2 && p == probe_pages[1]))) continue;
            uint64_t poff = (uint64_t)p * psize;
            if (poff >= clen) continue;
            size_t plen = (clen - poff < psize) ? (size_t)(clen - poff) : (size_t)psize;
            uint8_t stored[32], computed[32];
            if (read_exact(fd, pbuf, plen, slice_off + poff) == 0 &&
                read_exact(fd, stored, hsize, slice_off + sig_off + boff + hoff + (uint64_t)p * hsize) == 0 &&
                cd_hash_page(htype, hsize, pbuf, plen, computed) == 0) {
                if (memcmp(stored, computed, hsize) != 0) mismatch = 1;
            }
        }
        free(pbuf);
    }
    free(idx_buf);
    return mismatch;
}

/* Recompute all page hashes in every CS_CodeDirectory inside LC_CODE_SIGNATURE
 * of one slice, preserving ident, teamID, XML + DER entitlements, and special
 * slots intact. Returns 0 on success (updated >=0 CDs), -1 on I/O error. */
static int codesig_rehash_slice(int fd, uint64_t slice_off, uint64_t slice_size,
                                uint64_t sig_off, uint32_t sig_size) {
    if (sig_off == 0 || sig_size < 0x30 || sig_off + sig_size > slice_size) return 0;
    uint8_t *sb = malloc(sig_size);
    if (!sb) return -1;
    if (read_exact(fd, sb, sig_size, slice_off + sig_off) != 0) { free(sb); return -1; }

    uint32_t magic = BE32(sb);
    uint32_t nblobs = 0;
    if (magic == 0xfade0cc0u) {
        nblobs = BE32(sb + 8);
        if (nblobs == 0 || nblobs > 64 || 12u + nblobs * 8u > sig_size) { free(sb); return 0; }
    } else if (magic == 0xfade0c02u) {
        nblobs = 1;
    } else {
        free(sb);
        return 0;
    }

    const size_t BUFSZ = 1u << 20; /* 1 MiB streaming buffer (multiple of 4K..64K) */
    uint8_t *buf = malloc(BUFSZ);
    if (!buf) { free(sb); return -1; }

    int modified = 0;
    for (uint32_t i = 0; i < nblobs; i++) {
        uint32_t boff = (magic == 0xfade0cc0u) ? BE32(sb + 12u + i * 8u + 4) : 0;
        if ((uint64_t)boff + 0x2c > sig_size) continue;
        uint8_t *cd = sb + boff;
        if (BE32(cd) != 0xfade0c02u) continue;
        uint32_t bl = BE32(cd + 4);
        uint32_t ver = BE32(cd + 8);
        uint32_t hoff = BE32(cd + 16);
        uint32_t ncode = BE32(cd + 28);
        uint64_t clen = BE32(cd + 32);
        if (clen == 0 && ver >= 0x20300u && (uint64_t)boff + 0x48 <= sig_size)
            clen = ld64be(cd + 0x40);
        uint8_t hsize = cd[36], htype = cd[37], psize_log = cd[39];
        if (ncode == 0 || psize_log < 12 || psize_log > 16) continue;
        if (hsize != 20 && hsize != 32) continue;
        if ((uint64_t)hoff + (uint64_t)ncode * hsize > bl || (uint64_t)boff + bl > sig_size) continue;
        if (clen == 0 || clen > slice_size) continue;
        if (htype != 1 && htype != 2 && htype != 3) continue;

        uint32_t psize = 1u << psize_log;
        uint64_t pos = 0;
        uint32_t p = 0;
        while (p < ncode && pos < clen) {
            uint64_t rem = clen - pos;
            size_t chunk = (rem > BUFSZ) ? BUFSZ : (size_t)rem;
            if (read_exact(fd, buf, chunk, slice_off + pos) != 0) {
                free(buf); free(sb);
                return -1;
            }
            size_t off = 0;
            while (off < chunk && p < ncode) {
                size_t plen = (chunk - off < psize) ? (chunk - off) : (size_t)psize;
                uint8_t h[32];
                if (cd_hash_page(htype, hsize, buf + off, plen, h) != 0) {
                    free(buf); free(sb);
                    return -1;
                }
                uint8_t *slot = cd + hoff + (uint64_t)p * hsize;
                if (memcmp(slot, h, hsize) != 0) {
                    memcpy(slot, h, hsize);
                    modified = 1;
                }
                off += plen;
                p++;
            }
            pos += chunk;
        }
    }
    free(buf);

    int rc = 0;
    if (modified)
        rc = write_exact(fd, sb, sig_size, slice_off + sig_off);
    free(sb);
    return rc;
}

/* Parse the Mach-O at [slice_off, +slice_size) in fd; inspect
 * LC_ENCRYPTION_INFO_64 (cmd 0x2c) and LC_CODE_SIGNATURE (cmd 0x1d).
 * 0 = slice needs decrypt and/or CodeDirectory re-hash, 1 = clean/no work, -1 = malformed. */
static int slice_info_fd(int fd, uint64_t filesize, uint64_t slice_off, uint64_t slice_size,
                         uint32_t cputype, struct slice_entry *e) {
    if (slice_off + 0x20 > filesize || slice_off + slice_size > filesize) return -1;
    uint8_t hdr[0x20];
    if (read_exact(fd, hdr, 0x20, slice_off) != 0) return -1;
    if (ld32(hdr) != 0xfeedfacfu) return -1; /* MH_MAGIC_64 only */
    uint32_t ncmds = ld32(hdr + 0x10);
    if (ncmds > 0x3e8) return -1;
    uint32_t sizeofcmds = ld32(hdr + 0x14);
    if (sizeofcmds > 0x100000 || slice_size < (uint64_t)sizeofcmds + 0x20) return -1;
    uint8_t *cmds = malloc(sizeofcmds);
    if (!cmds) return -1;
    if (read_exact(fd, cmds, sizeofcmds, slice_off + 0x20) != 0) { free(cmds); return -1; }
    if (ncmds == 0 || sizeofcmds < 8) { free(cmds); return 1; }

    memset(e, 0, sizeof(*e));
    e->slice_off = slice_off;
    e->slice_size = slice_size;
    e->cputype = cputype;

    uint32_t enc_count = 0;
    int has_enc_cmd = 0;
    uint64_t off = 0;
    uint32_t i = 1;
    for (;;) {
        uint32_t cmd = ld32(cmds + off);
        uint32_t cmdsize = ld32(cmds + off + 4);
        if (cmdsize < 8) { free(cmds); return -1; }
        uint64_t next = off + cmdsize;
        if (next > sizeofcmds) { free(cmds); return -1; }
        if (cmd == 0x2c) { /* LC_ENCRYPTION_INFO_64 */
            if (cmdsize < 0x18) { free(cmds); return -1; }
            has_enc_cmd = 1;
            uint32_t cryptid = ld32(cmds + off + 0x10);
            uint32_t cryptsize = ld32(cmds + off + 0x0c);
            uint32_t cryptoff = ld32(cmds + off + 0x08);
            e->cryptoff = cryptoff;
            e->cryptsize = cryptsize;
            e->cryptid_off = slice_off + 0x30 + off; /* cryptid u32 file offset */
            if (cryptid == 1) {
                if (cryptsize == 0 || (cryptsize & 0xfff) != 0) { free(cmds); return -1; }
                if (slice_off + cryptoff + cryptsize > filesize) { free(cmds); return -1; }
                e->needs_decrypt = 1;
                enc_count++;
            } else if (cryptid != 0) {
                free(cmds);
                return -1;
            }
        } else if (cmd == 0x1d && cmdsize >= 0x10) { /* LC_CODE_SIGNATURE */
            uint32_t doff = ld32(cmds + off + 8);
            uint32_t dsize = ld32(cmds + off + 12);
            if (dsize > 0 && (uint64_t)doff + dsize <= slice_size) {
                e->sig_off = doff;
                e->sig_size = dsize;
            }
        }
        if (i >= ncmds) break;
        i++;
        if (next + 8 > sizeofcmds) break;
        off = next;
    }
    free(cmds);
    if (enc_count > 1) return -1;
    if (e->needs_decrypt) {
        e->needs_rehash = (e->sig_off > 0);
        return 0;
    }
    if (has_enc_cmd && e->sig_off > 0 &&
        codesig_needs_rehash(fd, slice_off, slice_size, e->sig_off, e->sig_size,
                             e->cryptid_off - slice_off, e->cryptoff)) {
        e->needs_rehash = 1;
        return 0;
    }
    return 1;
}

/* Decrypt and/or re-hash CodeDirectory page slots for one bundle binary. */
static void decrypt_one(const char *sinf_path, const char *supf_path, const char *binpath) {
    struct stat ost;
    if (stat(binpath, &ost) != 0 || !S_ISREG(ost.st_mode) || ost.st_size <= 0x1f) {
        g_err++;
        fprintf(stderr, "FAILED %s\n", binpath);
        return;
    }

    /* Fast read-only probe first: avoids copying hundreds of MB per poll when
     * every slice already has cryptid==0 and a valid page-0 CodeDirectory hash. */
    int rfd = open(binpath, O_RDONLY);
    if (rfd < 0) {
        g_err++;
        fprintf(stderr, "FAILED %s\n", binpath);
        return;
    }
    uint64_t filesize = (uint64_t)ost.st_size;
    uint8_t hdr8[8];
    if (read_exact(rfd, hdr8, 8, 0) != 0) {
        close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
    }

    struct slice_entry entries[MAXSLICES];
    int nentries = 0;
    int any_decrypt = 0, any_rehash = 0;

    if (hdr8[0] == 0xcf && hdr8[1] == 0xfa && hdr8[2] == 0xed && hdr8[3] == 0xfe) {
        uint8_t hdr12[12];
        if (read_exact(rfd, hdr12, 12, 0) != 0) {
            close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
        uint32_t cpusub = ld32(hdr12 + 8);
        struct slice_entry e;
        int r = slice_info_fd(rfd, filesize, 0, filesize, cpusub, &e);
        if (r == 0) {
            entries[nentries++] = e;
            any_decrypt |= e.needs_decrypt;
            any_rehash |= e.needs_rehash;
        } else if (r < 0) {
            close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
    } else if (hdr8[0] == 0xca && hdr8[1] == 0xfe && hdr8[2] == 0xba && (hdr8[3] & 0xfe) == 0xbe) {
        uint32_t nfat = BE32(hdr8 + 4);
        if (nfat == 0 || nfat > 0x10) {
            close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
        int wide = (hdr8[3] == 0xbf);
        uint32_t entsize = wide ? 0x20 : 0x14;
        uint64_t table_size = (uint64_t)entsize * nfat;
        if (table_size + 8 > filesize) {
            close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
        uint8_t *table = malloc(table_size);
        if (!table) {
            close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
        if (read_exact(rfd, table, table_size, 8) != 0) {
            free(table); close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
        for (uint32_t i = 0; i < nfat; i++) {
            uint8_t *e = table + (uint64_t)i * entsize;
            uint32_t cputype = BE32(e);
            uint32_t cpusub = BE32(e + 4);
            uint64_t off, size;
            if (wide) {
                off = ld64be(e + 8);
                size = ld64be(e + 16);
            } else {
                off = BE32(e + 8);
                size = BE32(e + 12);
            }
            if (cputype != 0x0100000cu) continue; /* CPU_TYPE_ARM64 only */
            struct slice_entry ent;
            int r = slice_info_fd(rfd, filesize, off, size, cpusub, &ent);
            if (r == 0) {
                if (nentries >= MAXSLICES) {
                    free(table); close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
                }
                entries[nentries++] = ent;
                any_decrypt |= ent.needs_decrypt;
                any_rehash |= ent.needs_rehash;
            } else if (r < 0) {
                free(table); close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
            }
        }
        free(table);
    } else {
        close(rfd); g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
    }

    if (nentries == 0 || (!any_decrypt && !any_rehash)) {
        close(rfd);
        g_count++;
        return;
    }

    uint8_t *sinf = NULL, *supf = NULL;
    uint64_t sinf_size = 0, supf_size = 0;
    if (any_decrypt) {
        sinf = readfile(sinf_path, &sinf_size);
        supf = readfile(supf_path, &supf_size);
        if (!sinf || !supf) {
            close(rfd); free(sinf); free(supf);
            g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
    }

    /* Fresh vnode: decrypt/re-hash into a temp copy in the same directory, then
     * rename over the original. XNU caches a vnode's code signature, so
     * overwriting an installed binary in place makes the next exec die with CS_INVALID. */
    const char *slash = strrchr(binpath, '/');
    char tmpl[PATHBUF + 16];
    if (slash)
        snprintf(tmpl, sizeof(tmpl), "%.*s/.sfdtmpXXXXXX", (int)(slash - binpath), binpath);
    else
        snprintf(tmpl, sizeof(tmpl), ".sfdtmpXXXXXX");
    int fd = mkstemp(tmpl);
    if (fd < 0) {
        close(rfd); free(sinf); free(supf);
        g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
    }
    if (lseek(rfd, 0, SEEK_SET) != 0) {
        close(rfd); close(fd); unlink(tmpl); free(sinf); free(supf);
        g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
    }
    {
        uint8_t *cp = malloc(1u << 20);
        if (!cp) {
            close(rfd); close(fd); unlink(tmpl); free(sinf); free(supf);
            g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
        }
        for (;;) {
            ssize_t r = read(rfd, cp, 1u << 20);
            if (r == 0) break;
            if (r < 0) {
                free(cp); close(rfd); close(fd); unlink(tmpl); free(sinf); free(supf);
                g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
            }
            uint64_t put = 0;
            while (put < (uint64_t)r) {
                ssize_t w = write(fd, cp + put, (size_t)(r - put));
                if (w <= 0) {
                    free(cp); close(rfd); close(fd); unlink(tmpl); free(sinf); free(supf);
                    g_err++; fprintf(stderr, "FAILED %s\n", binpath); return;
                }
                put += (uint64_t)w;
            }
        }
        free(cp);
        close(rfd);
    }

    uint64_t total_pages = 0;
    uint32_t rehashed_slices = 0;

    if (any_decrypt) {
    /* --- sinf: sinf{ frma, schm, schi{ user, key, iviv, righ, name, priv }, sign } -> app key.
     * The top atom is "sinf"; schi is one of its children (frma/schm precede it in real
     * bundles), and name/iviv/priv are children of schi. The chunk walker finds each. --- */
    uint64_t pos = 0;
    uint32_t len0 = BE32(sinf + pos);
    if (len0 < 8 || pos + len0 > sinf_size) goto fail;
    if (ld32(sinf + pos + 4) != TAG_SINF) goto fail;
    uint64_t sinf_data = pos + 8;
    uint64_t sinf_end = pos + len0;

    uint64_t schi_hdr = 0, schi_end = 0;
    if (atom(sinf, sinf_data, sinf_end, TAG_SCHI, &schi_hdr, &schi_end) != 0) goto fail;
    uint64_t schi_data = schi_hdr;          /* atom() returns the payload start: schi's children begin here */
    uint64_t schi_pay_end = schi_end;       /* schi payload end */

    uint64_t name_off = 0, name_end = 0, iviv_off = 0, iviv_end = 0;
    uint64_t priv_data = 0, priv_end = 0;
    if (atom(sinf, schi_data, schi_pay_end, TAG_NAME, &name_off, &name_end) != 0) goto fail;
    if (atom(sinf, schi_data, schi_pay_end, TAG_IVIV, &iviv_off, &iviv_end) != 0) goto fail;
    if (atom(sinf, schi_data, schi_pay_end, TAG_PRIV, &priv_data, &priv_end) != 0) goto fail;
    const uint8_t *name_data = sinf + name_off;
    const uint8_t *iviv_data = sinf + iviv_off;
    uint64_t name_paylen = name_end - name_off;
    uint64_t iviv_len = iviv_end - iviv_off;
    (void)iviv_len;

    /* priv IV = MD5(name payload string || first 16 bytes of iviv payload).
     * name payload is NUL-trimmed like the original (strlen within the chunk). */
    uint64_t name_len = name_paylen;
    {
        uint64_t n = 0;
        int found_nul = 0;
        while (n < name_paylen) {
            if (name_data[n] == 0) { found_nul = 1; break; }
            n++;
        }
        if (found_nul) name_len = n;
    }
    uint64_t priv_len = priv_end - priv_data;

    uint8_t md5iv[16];
    {
        uint8_t *mvin = malloc(name_len + 16);
        memcpy(mvin, name_data, name_len);
        memcpy(mvin + name_len, iviv_data, 16);
        md5(mvin, (size_t)(name_len + 16), md5iv);
        free(mvin);
    }
    uint8_t plain[0x1c0];
    memset(plain, 0, sizeof(plain));
    {
        uint8_t key[16];
        for (int i = 0; i < 16; i++) key[i] = g_cred[i] ^ 0x30;
        uint64_t plen = priv_len;
        if (plen == 0x1c0 || plen == 0x1b0) {
            aes128_cbc_dec(key, md5iv, sinf + priv_data, plen, plain);
        } else if (plen == 0x1b8) {
            /* 440-byte priv (v3/older sinf): 432-byte CBC payload + 8 trailing zero bytes */
            int z = 1;
            for (int i = 0; i < 8; i++) if (sinf[priv_data + 0x1b0 + i] != 0) z = 0;
            if (!z) goto fail;
            aes128_cbc_dec(key, md5iv, sinf + priv_data, 0x1b0, plain);
        } else {
            goto fail;
        }
        if (ld32(plain) != TAG_ITUN || ld32(plain + 0x14) != TAG_KEY || ld32(plain + 0x2c) != TAG_IVIV)
            goto fail;
    }
    uint8_t app_key[16];
    memcpy(app_key, plain + 0x18, 16);

    if (supf_size < 0xc) goto fail;
    uint8_t supf_ver = supf[0];
    if (supf_ver != 3 && supf_ver != 5) goto fail;
    /* version-string filter from the original _process_scinfo: the original fails when
     *   !(v16==0x3035 ? c3=='7' : 0) && !(v16==0x3135 ? c3=='0' : 0) && (v16==0x3136 ? c3!='2' : 1)
     * so it accepts exactly "507", "510", "612" (v16 = LE u16 of supf[1..2], c3 = supf[3]). */
    {
        uint16_t v16 = supf[1] | (supf[2] << 8);
        uint8_t c3 = supf[3];
        int ok = (v16 == 0x3035 && c3 == '7')      /* "507" */
               || (v16 == 0x3135 && c3 == '0')     /* "510" */
               || (v16 == 0x3136 && c3 == '2');    /* "612" */
        if (!ok) goto fail;
    }
    uint32_t nrec = BE32(supf + 8);
    if (nrec == 0 || nrec > 16) goto fail;
    uint32_t hdrlen = (supf_ver == 3) ? 0x20 : 0xc;

    for (int ei = 0; ei < nentries; ei++) {
        struct slice_entry *e = &entries[ei];
        if (!e->needs_decrypt) continue;
        uint32_t npages = (uint32_t)(e->cryptsize >> 12);
        /* find the supf record matching this slice's cpusubtype */
        uint64_t rpos = 0xc;
        const uint8_t *rec = NULL;
        uint32_t npage_recs = 0;
        for (uint32_t i = 0; i < nrec; i++) {
            if (rpos + 4 > supf_size) goto fail;
            uint32_t rlen = BE32(supf + rpos);
            if (rlen < 8 || rpos + 4 + rlen > supf_size) goto fail;
            const uint8_t *r = supf + rpos;
            /* e->cputype holds the slice's cpusubtype (0x80000002 for arm64e) */
            if (BE32(r + 4) == 0x0100000cu && BE32(r + 8) == e->cputype) {
                rec = r + 4 + hdrlen;
                npage_recs = BE32(r + hdrlen);
                if (npage_recs < npages) goto fail;
                if ((uint64_t)hdrlen + ((uint64_t)npage_recs << 5) > rlen) goto fail;
                break;
            }
            rpos += rlen + 4;
        }
        if (!rec) goto fail;

        uint64_t base_page = (e->cryptoff + e->slice_off) >> 12;
        for (uint32_t p = 0; p < npages; p++) {
            const uint8_t *rp = rec + ((uint64_t)p << 5);
            uint64_t pageidx = base_page + p;
            uint64_t v = pageidx;
            uint64_t packed = ((v << 36) & 0xff0000000000ull)
                            | ((v & 0xf) << 52)
                            | (((v >> 12) & 0xff) << 32)
                            | (((v >> 20) & 0xff) << 24)
                            | ((v >> 12) & 0xf0000ull);
            uint8_t in16[16], t1[16], t2[16], t3[16], s1[16], s2[16], s3[16], s4[16], pkey[16];
            memcpy(in16, rp + 8, 8);
            memcpy(in16 + 8, &packed, 8);
            aes128_ecb_enc_block(app_key, in16, t1);
            aes128_ecb_enc_block(app_key, rp, t2);
            memcpy(in16, &packed, 8);
            memcpy(in16 + 8, rp, 8);
            aes128_ecb_enc_block(app_key, in16, t3);
            /* s1 = pairswap(t1): per-u16-lane byte exchange */
            for (int i = 0; i < 16; i += 2) { s1[i] = t1[i + 1]; s1[i + 1] = t1[i]; }
            finish(s1, s2);
            /* s2 = finish(s1) ^ pairswap(t2); s3 = finish(s2) ^ pairswap(t3); s4 = finish(s3) */
            for (int i = 0; i < 16; i++) s2[i] ^= t2[i ^ 1];
            finish(s2, s3);
            for (int i = 0; i < 16; i++) s3[i] ^= t3[i ^ 1];
            finish(s3, s4);
            /* final key: pkey = pairswap(s4) — plain per-pair exchange */
            for (int i = 0; i < 16; i += 2) { pkey[i] = s4[i + 1]; pkey[i + 1] = s4[i]; }

            uint64_t ct_off = e->slice_off + e->cryptoff + ((uint64_t)p << 12);
            uint8_t ct[0x1000], pt[0x1000];
            if (read_exact(fd, ct, 0x1000, ct_off) != 0) goto fail;
            aes128_cbc_dec(pkey, rp + 16, ct, 0x1000, pt);
            if (write_exact(fd, pt, 0x1000, ct_off) != 0) goto fail;
            total_pages++;
        }
        /* clear cryptid */
        uint8_t zb[4] = { 0, 0, 0, 0 };
        if (write_exact(fd, zb, 4, e->cryptid_off) != 0) goto fail;
    }
    } /* if (any_decrypt) */

    for (int ei = 0; ei < nentries; ei++) {
        struct slice_entry *e = &entries[ei];
        if (!e->needs_rehash) continue;
        if (codesig_rehash_slice(fd, e->slice_off, e->slice_size, e->sig_off, e->sig_size) != 0)
            goto fail;
        rehashed_slices++;
    }

    g_count++;
    g_pages += total_pages;
    if (rehashed_slices > 0) g_rehashed++;
    if (total_pages > 0 || rehashed_slices > 0) {
        printf("decrypted pages=%llu rehashed=%u %s\n",
               (unsigned long long)total_pages, rehashed_slices, binpath);
        /* fresh vnode over the original (see mkstemp above) */
        if (fsync(fd) != 0) goto fail;
        if (fchmod(fd, ost.st_mode & 07777) != 0 || fchown(fd, ost.st_uid, ost.st_gid) != 0) goto fail;
        if (rename(tmpl, binpath) != 0) goto fail;
    } else {
        unlink(tmpl); /* nothing changed: drop the temp copy */
    }
    close(fd);
    free(sinf);
    free(supf);
    return;

fail:
    g_err++;
    fprintf(stderr, "FAILED %s\n", binpath);
    close(fd);
    unlink(tmpl);
    free(sinf);
    free(supf);
}

static void process_scinfo(const char *scinfo_dir, const char *app_dir);

static void walk(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *nm = de->d_name;
        int process;
        if (nm[0] != '.') {
            process = 1;
        } else {
            process = (nm[1] != 0) && !(nm[1] == '.' && nm[2] == 0);
        }
        if (!process) continue;
        char path[4096];
        snprintf(path, sizeof(path), "%s/%s", dir, nm);
        struct stat st;
        if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (strcmp(nm, "SC_Info") == 0) {
            process_scinfo(path, dir);
        } else {
            walk(path);
        }
    }
    closedir(d);
}

static void process_scinfo(const char *scinfo_dir, const char *app_dir) {
    DIR *d = opendir(scinfo_dir);
    if (!d) return;
    static char names[MAXNAMES][NAMELEN];
    static char paths[MAXNAMES][NAMELEN];
    int nnames = 0;
    memset(paths, 0, sizeof(paths));
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *nm = de->d_name;
        size_t len = strlen(nm);
        int is_old_supf; /* ".supf" (v7=1) vs ".v5.supf" (v7=0) */
        size_t strip;
        if (len >= 8 && strcmp(nm + len - 8, ".v5.supf") == 0) {
            is_old_supf = 0;
            strip = len - 8;
        } else if (len >= 5 && strcmp(nm + len - 5, ".supf") == 0) {
            is_old_supf = 1;
            strip = len - 5;
        } else {
            continue;
        }
        if (strip >= NAMELEN) continue;
        char base[NAMELEN];
        memcpy(base, nm, strip);
        base[strip] = 0;
        int idx = -1;
        for (int i = 0; i < nnames; i++)
            if (strcmp(names[i], base) == 0) { idx = i; break; }
        if (idx < 0) {
            if (nnames >= MAXNAMES) continue;
            idx = nnames++;
            memcpy(names[idx], base, strip + 1);
        }
        char p[PATHBUF];
        snprintf(p, sizeof(p), "%s/%s", scinfo_dir, nm);
        if (!is_old_supf || paths[idx][0] == 0)
            memcpy(paths[idx], p, strlen(p) + 1);
    }
    closedir(d);
    if (nnames < 1) return;

    for (int i = 0; i < nnames; i++) {
        const char *supf_path = paths[i];
        size_t sl = strlen(supf_path);
        int not_v5 = !(sl >= 8 && strcmp(supf_path + sl - 8, ".v5.supf") == 0);
        const char *name = names[i];
        char binpath[PATHBUF];
        snprintf(binpath, sizeof(binpath), "%s/%s", app_dir, name);
        struct stat st;
        if (stat(binpath, &st) != 0) continue;

        char cand_a[PATHBUF], cand_b[PATHBUF], sinf_path[PATHBUF + NAMELEN + 8];
        sinf_path[0] = 0;
        snprintf(cand_a, sizeof(cand_a), not_v5 ? "%s/%s.sinf" : "%s/%s.v4.sinf", scinfo_dir, name);
        snprintf(cand_b, sizeof(cand_b), not_v5 ? "%s/%s.v4.sinf" : "%s/%s.sinf", scinfo_dir, name);
        if (stat(cand_a, &st) == 0) {
            snprintf(sinf_path, sizeof(sinf_path), "%s", cand_a);
        } else if (stat(cand_b, &st) == 0) {
            snprintf(sinf_path, sizeof(sinf_path), "%s", cand_b);
        } else {
            /* app_dir ends ".app": pick the best sinf inside app_dir/SC_Info */
            size_t alen = strlen(app_dir);
            if (alen >= 4 && strcmp(app_dir + alen - 4, ".app") == 0) {
                char scdir[PATHBUF];
                snprintf(scdir, sizeof(scdir), "%s/SC_Info", app_dir);
                DIR *sd = opendir(scdir);
                if (sd) {
                    char best[256];
                    best[0] = 0;
                    int bestp = 0x63;
                    char want_a[PATHBUF], want_b[PATHBUF];
                    snprintf(want_a, sizeof(want_a), "%s.sinf", name);
                    snprintf(want_b, sizeof(want_b), "%s.v4.sinf", name);
                    struct dirent *e2;
                    while ((e2 = readdir(sd)) != NULL) {
                        const char *n2 = e2->d_name;
                        size_t l2 = strlen(n2);
                        if (l2 < 5 || strcmp(n2 + l2 - 5, ".sinf") != 0) continue;
                        int prio;
                        if (strcmp(n2, want_a) == 0) prio = 0;
                        else if (strcmp(n2, want_b) == 0) prio = 1;
                        else if (l2 < 8) prio = 2;
                        else if (strcmp(n2 + l2 - 8, ".v4.sinf") == 0) prio = 3;
                        else prio = 2;
                        if (prio < bestp) {
                            bestp = prio;
                            size_t cp = l2 < 255 ? l2 : 255;
                            memcpy(best, n2, cp);
                            best[cp] = 0;
                        }
                    }
                    closedir(sd);
                    if (best[0])
                        snprintf(sinf_path, sizeof(sinf_path), "%s/%s", scdir, best);
                }
            }
            /* the original truncates app_dir at the last '/' here and moves on;
             * it is a no-op for the result (app_dir is reloaded each iteration) */
        }
        if (!sinf_path[0]) continue;
        decrypt_one(sinf_path, supf_path, binpath);
    }
}

#ifndef SFD_NO_MAIN
int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <credential16.bin> <bundle-dir>\n", argv[0]);
        return 2;
    }
    uint64_t cred_size = 0;
    uint8_t *cred = readfile(argv[1], &cred_size);
    if (!cred || cred_size != 16) {
        fwrite("credential must be 16 bytes\n", 1, 28, stderr);
        return 2;
    }
    g_cred = cred;
    walk(argv[2]);
    printf("decrypted-binaries=%u pages=%llu rehashed=%u errors=%u\n", g_count,
           (unsigned long long)g_pages, g_rehashed, g_err);
    return g_err != 0;
}
#endif /* SFD_NO_MAIN */