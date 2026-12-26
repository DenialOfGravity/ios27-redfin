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
 * After all pages of a slice, the cryptid u32 in the Mach-O is zeroed.
 *
 * Usage: sweetfpdecrypt <credential16.bin> <bundle-dir>
 * Walks <bundle-dir> recursively; every SC_Info dir it meets decrypts the
 * sibling Mach-O of each .supf/.v5.supf entry. Prints
 *   decrypted-binaries=%d pages=%ld errors=%d
 * and exits 1 if any bundle failed.
 *
 * Crypto is embedded (AES-128 + MD5): the iOS 27.3 SDK has no CommonCrypto
 * headers, and the output is identical to CCCrypt's.
 * Private material (secret-scan bars this path from git): keys never live here.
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

static uint8_t *g_cred;   /* 16-byte FairPlay credential */
static uint32_t g_count;  /* decrypted binaries */
static uint64_t g_pages;  /* decrypted pages */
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

/* One encrypted Mach-O slice: where its crypt region lives in the file. */
struct slice_entry {
    uint64_t slice_off;   /* file offset of the slice (0 for thin) */
    uint64_t cryptoff;    /* LC_ENCRYPTION_INFO_64 cryptoff */
    uint64_t cryptsize;
    uint64_t cryptid_off; /* file offset of the cryptid u32 */
    uint32_t cputype;     /* cpusubtype as the supf record stores it */
};

/* Parse the Mach-O at [slice_off, +slice_size) in fd; find its single
 * LC_ENCRYPTION_INFO_64 (cmd 0x2c) with cryptid==1.
 * 0 = one encrypted slice, 1 = none/not encrypted, -1 = malformed. */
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
    uint32_t count = 0;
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
            uint32_t cryptid = ld32(cmds + off + 0x10);
            if (cryptid == 0) { free(cmds); return 1; }
            if (cryptid != 1) { free(cmds); return -1; }
            uint32_t cryptsize = ld32(cmds + off + 0x0c);
            uint32_t cryptoff = ld32(cmds + off + 0x08);
            if (cryptsize == 0 || (cryptsize & 0xfff) != 0) { free(cmds); return -1; }
            if (slice_off + cryptoff + cryptsize > filesize) { free(cmds); return -1; }
            e->slice_off = slice_off;
            e->cryptoff = cryptoff;
            e->cryptsize = cryptsize;
            e->cryptid_off = slice_off + 0x30 + off; /* cryptid u32 file offset */
            e->cputype = cputype;
            count++;
        }
        if (i >= ncmds) break;
        i++;
        if (next + 8 > sizeofcmds) break;
        off = next;
    }
    free(cmds);
    return count == 1 ? 0 : (count == 0 ? 1 : -1);
}

/* Decrypt one bundle: sinf gives the app key, supf the per-page records. */
static void decrypt_one(const char *sinf_path, const char *supf_path, const char *binpath) {
    uint64_t sinf_size = 0, supf_size = 0;
    uint8_t *sinf = readfile(sinf_path, &sinf_size);
    uint8_t *supf = readfile(supf_path, &supf_size);
    if (!sinf || !supf) {
        free(sinf); free(supf);
        g_err++;
        fprintf(stderr, "FAILED %s\n", binpath);
        return;
    }
    struct stat ost;
    if (stat(binpath, &ost) != 0 || !S_ISREG(ost.st_mode) || ost.st_size <= 0x1f) {
        free(sinf); free(supf);
        g_err++;
        fprintf(stderr, "FAILED %s\n", binpath);
        return;
    }
    /* Fresh vnode: decrypt into a temp copy in the same directory, then rename
     * over the original. XNU caches a vnode's code signature, so overwriting an
     * installed binary in place makes the next exec die with CS_INVALID. */
    const char *slash = strrchr(binpath, '/');
    char tmpl[PATHBUF + 16];
    if (slash)
        snprintf(tmpl, sizeof(tmpl), "%.*s/.sfdtmpXXXXXX", (int)(slash - binpath), binpath);
    else
        snprintf(tmpl, sizeof(tmpl), ".sfdtmpXXXXXX");
    int fd = mkstemp(tmpl);
    if (fd < 0) {
        free(sinf); free(supf);
        g_err++;
        fprintf(stderr, "FAILED %s\n", binpath);
        return;
    }
    {
        int ofd = open(binpath, O_RDONLY);
        if (ofd < 0) { close(fd); unlink(tmpl); free(sinf); free(supf); g_err++;
                       fprintf(stderr, "FAILED %s\n", binpath); return; }
        uint8_t *cp = malloc(1u << 20);
        if (!cp) { close(ofd); close(fd); unlink(tmpl); free(sinf); free(supf); g_err++;
                   fprintf(stderr, "FAILED %s\n", binpath); return; }
        for (;;) {
            ssize_t r = read(ofd, cp, 1u << 20);
            if (r == 0) break;
            if (r < 0) { free(cp); close(ofd); close(fd); unlink(tmpl); free(sinf); free(supf); g_err++;
                         fprintf(stderr, "FAILED %s\n", binpath); return; }
            uint64_t put = 0;
            while (put < (uint64_t)r) {
                ssize_t w = write(fd, cp + put, (size_t)(r - put));
                if (w <= 0) { free(cp); close(ofd); close(fd); unlink(tmpl); free(sinf); free(supf); g_err++;
                             fprintf(stderr, "FAILED %s\n", binpath); return; }
                put += (uint64_t)w;
            }
        }
        free(cp);
        close(ofd);
    }
    struct stat st;
    if (fstat(fd, &st) != 0) goto fail;
    uint64_t filesize = st.st_size;
    uint8_t hdr8[8];
    if (read_exact(fd, hdr8, 8, 0) != 0) goto fail;

    struct slice_entry entries[MAXSLICES];
    int nentries = 0;
    uint64_t total_pages = 0;

    if (hdr8[0] == 0xcf && hdr8[1] == 0xfa && hdr8[2] == 0xed && hdr8[3] == 0xfe) {
        /* thin MH_MAGIC_64 */
        uint8_t hdr12[12];
        if (read_exact(fd, hdr12, 12, 0) != 0) goto fail;
        uint32_t cpusub = ld32(hdr12 + 8);
        struct slice_entry e;
        int r = slice_info_fd(fd, filesize, 0, filesize, cpusub, &e);
        if (r == 0) {
            entries[nentries++] = e;
        } else if (r < 0) {
            goto fail;
        } else {
            goto ok; /* not encrypted: nothing to do, count it */
        }
    } else if (hdr8[0] == 0xca && hdr8[1] == 0xfe && hdr8[2] == 0xba && (hdr8[3] & 0xfe) == 0xbe) {
        /* fat: cafebabe (20-byte BE fat_arch) or cafebabf (32-byte, 64-bit offsets) */
        uint32_t nfat = BE32(hdr8 + 4);
        if (nfat == 0 || nfat > 0x10) goto fail;
        int wide = (hdr8[3] == 0xbf);
        uint32_t entsize = wide ? 0x20 : 0x14;
        uint64_t table_size = (uint64_t)entsize * nfat;
        if (table_size + 8 > filesize) goto fail;
        uint8_t *table = malloc(table_size);
        if (!table) goto fail;
        if (read_exact(fd, table, table_size, 8) != 0) { free(table); goto fail; }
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
            int r = slice_info_fd(fd, filesize, off, size, cpusub, &ent);
            if (r == 0) {
                if (nentries >= MAXSLICES) { free(table); goto fail; }
                entries[nentries++] = ent;
            } else if (r < 0) {
                free(table);
                goto fail;
            }
        }
        free(table);
    } else {
        goto fail;
    }

    if (nentries == 0) goto ok;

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
    {
        uint8_t key[16];
        for (int i = 0; i < 16; i++) key[i] = g_cred[i] ^ 0x30;
        uint64_t plen = priv_len;
        if (plen == 0x1c0) {
            aes128_cbc_dec(key, md5iv, sinf + priv_data, plen, plain);
        } else if (plen == 0x1b8) {
            aes128_cbc_dec(key, md5iv, sinf + priv_data, plen, plain);
            int z = 1;
            for (int i = 0; i < 8; i++) if (plain[0x1b0 + i] != 0) z = 0;
            if (!z) goto fail;
            plen = 0x1b0;
        } else {
            goto fail;
        }
        (void)plen;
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

ok:
    g_count++;
    g_pages += total_pages;
    if (total_pages > 0)
        printf("decrypted pages=%llu %s\n", (unsigned long long)total_pages, binpath);
    if (total_pages > 0) {
        /* fresh vnode over the original (see mkstemp above) */
        if (fsync(fd) != 0) goto fail;
        if (fchmod(fd, ost.st_mode & 07777) != 0 || fchown(fd, ost.st_uid, ost.st_gid) != 0) goto fail;
        if (rename(tmpl, binpath) != 0) goto fail;
    } else {
        unlink(tmpl); /* nothing encrypted: drop the temp copy */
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
    printf("decrypted-binaries=%u pages=%llu errors=%u\n", g_count,
           (unsigned long long)g_pages, g_err);
    return g_err != 0;
}
#endif /* SFD_NO_MAIN */