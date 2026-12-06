/* Key derivation adapted from uzyn/flipper-bambu, GPL-3.0.
 * Copyright (c) U-Zyn Chua. See LICENSE and README.
 */
#include "bambu_keys.h"
#include <furi.h>
#include <string.h>
typedef struct {
    uint8_t data[64];
    uint32_t data_len;
    uint64_t bit_len;
    uint32_t state[8];
} BambuSha256Context;

static inline uint32_t bambu_sha256_rotr(uint32_t value, uint32_t bits) {
    return (value >> bits) | (value << (32 - bits));
}

static inline uint32_t bambu_sha256_ch(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (~x & z);
}

static inline uint32_t bambu_sha256_maj(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (x & z) ^ (y & z);
}

static inline uint32_t bambu_sha256_ep0(uint32_t x) {
    return bambu_sha256_rotr(x, 2) ^ bambu_sha256_rotr(x, 13) ^ bambu_sha256_rotr(x, 22);
}

static inline uint32_t bambu_sha256_ep1(uint32_t x) {
    return bambu_sha256_rotr(x, 6) ^ bambu_sha256_rotr(x, 11) ^ bambu_sha256_rotr(x, 25);
}

static inline uint32_t bambu_sha256_sig0(uint32_t x) {
    return bambu_sha256_rotr(x, 7) ^ bambu_sha256_rotr(x, 18) ^ (x >> 3);
}

static inline uint32_t bambu_sha256_sig1(uint32_t x) {
    return bambu_sha256_rotr(x, 17) ^ bambu_sha256_rotr(x, 19) ^ (x >> 10);
}

static void bambu_sha256_transform(BambuSha256Context* context, const uint8_t data[64]) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
    };

    uint32_t message[64];
    for(size_t i = 0, j = 0; i < 16; i++, j += 4) {
        message[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j + 1] << 16) |
                     ((uint32_t)data[j + 2] << 8) | ((uint32_t)data[j + 3]);
    }

    for(size_t i = 16; i < 64; i++) {
        message[i] = bambu_sha256_sig1(message[i - 2]) + message[i - 7] +
                     bambu_sha256_sig0(message[i - 15]) + message[i - 16];
    }

    uint32_t a = context->state[0];
    uint32_t b = context->state[1];
    uint32_t c = context->state[2];
    uint32_t d = context->state[3];
    uint32_t e = context->state[4];
    uint32_t f = context->state[5];
    uint32_t g = context->state[6];
    uint32_t h = context->state[7];

    for(size_t i = 0; i < 64; i++) {
        uint32_t t1 = h + bambu_sha256_ep1(e) + bambu_sha256_ch(e, f, g) + k[i] + message[i];
        uint32_t t2 = bambu_sha256_ep0(a) + bambu_sha256_maj(a, b, c);

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    context->state[0] += a;
    context->state[1] += b;
    context->state[2] += c;
    context->state[3] += d;
    context->state[4] += e;
    context->state[5] += f;
    context->state[6] += g;
    context->state[7] += h;
}

static void bambu_sha256_init(BambuSha256Context* context) {
    context->data_len = 0;
    context->bit_len = 0;
    context->state[0] = 0x6a09e667;
    context->state[1] = 0xbb67ae85;
    context->state[2] = 0x3c6ef372;
    context->state[3] = 0xa54ff53a;
    context->state[4] = 0x510e527f;
    context->state[5] = 0x9b05688c;
    context->state[6] = 0x1f83d9ab;
    context->state[7] = 0x5be0cd19;
}

static void bambu_sha256_update(BambuSha256Context* context, const uint8_t* data, size_t len) {
    for(size_t i = 0; i < len; i++) {
        context->data[context->data_len++] = data[i];
        if(context->data_len == 64) {
            bambu_sha256_transform(context, context->data);
            context->bit_len += 512;
            context->data_len = 0;
        }
    }
}

static void bambu_sha256_final(BambuSha256Context* context, uint8_t hash[32]) {
    uint32_t i = context->data_len;

    context->data[i++] = 0x80;
    if(i > 56) {
        while(i < 64) {
            context->data[i++] = 0x00;
        }
        bambu_sha256_transform(context, context->data);
        i = 0;
    }

    while(i < 56) {
        context->data[i++] = 0x00;
    }

    context->bit_len += (uint64_t)context->data_len * 8;
    context->data[56] = (uint8_t)(context->bit_len >> 56);
    context->data[57] = (uint8_t)(context->bit_len >> 48);
    context->data[58] = (uint8_t)(context->bit_len >> 40);
    context->data[59] = (uint8_t)(context->bit_len >> 32);
    context->data[60] = (uint8_t)(context->bit_len >> 24);
    context->data[61] = (uint8_t)(context->bit_len >> 16);
    context->data[62] = (uint8_t)(context->bit_len >> 8);
    context->data[63] = (uint8_t)(context->bit_len);
    bambu_sha256_transform(context, context->data);

    for(i = 0; i < 4; i++) {
        hash[i] = (uint8_t)((context->state[0] >> (24 - i * 8)) & 0x000000ff);
        hash[i + 4] = (uint8_t)((context->state[1] >> (24 - i * 8)) & 0x000000ff);
        hash[i + 8] = (uint8_t)((context->state[2] >> (24 - i * 8)) & 0x000000ff);
        hash[i + 12] = (uint8_t)((context->state[3] >> (24 - i * 8)) & 0x000000ff);
        hash[i + 16] = (uint8_t)((context->state[4] >> (24 - i * 8)) & 0x000000ff);
        hash[i + 20] = (uint8_t)((context->state[5] >> (24 - i * 8)) & 0x000000ff);
        hash[i + 24] = (uint8_t)((context->state[6] >> (24 - i * 8)) & 0x000000ff);
        hash[i + 28] = (uint8_t)((context->state[7] >> (24 - i * 8)) & 0x000000ff);
    }
}

#define BAMBU_SHA256_BLOCK_SIZE 64

// HMAC-SHA256 restricted to keys no longer than the SHA-256 block size. RFC 2104
// hashes an oversized key down to 32 bytes first; that branch is omitted because
// both call sites pass a compile-time-constant 16 (the master key) or 32 (the
// PRK), and carrying it costs a third BambuSha256Context on a 5 KB thread stack.
//
// The guard is furi_check, not furi_assert: furi_assert is gated on
// `#ifdef FURI_DEBUG` (furi/core/check.h:77), which no shipped build defines, so
// it would compile to nothing. (NDEBUG is not the switch — fbt defines it in
// every configuration, DEBUG=1 included.) What is being guarded is a stack
// buffer overflow inside key derivation.
//
// The guard is free as written: GCC's IPA constant propagation proves
// key_len is 16 or 32 from the two call sites and deletes the comparison
// entirely. It reappears the moment a call site the compiler cannot bound
// is added, which is the case it exists for.
static void bambu_hmac_sha256(
    const uint8_t* key,
    size_t key_len,
    const uint8_t* data,
    size_t data_len,
    uint8_t out[32]) {
    furi_check(key_len <= BAMBU_SHA256_BLOCK_SIZE);

    uint8_t pad[BAMBU_SHA256_BLOCK_SIZE];
    uint8_t inner_hash[32];
    BambuSha256Context context;

    // HMAC zero-pads the key out to the block size, so every byte past key_len
    // is the pad constant unchanged.
    memset(pad, 0x36, sizeof(pad));
    for(size_t i = 0; i < key_len; i++) {
        pad[i] ^= key[i];
    }

    bambu_sha256_init(&context);
    bambu_sha256_update(&context, pad, sizeof(pad));
    bambu_sha256_update(&context, data, data_len);
    bambu_sha256_final(&context, inner_hash);

    memset(pad, 0x5C, sizeof(pad));
    for(size_t i = 0; i < key_len; i++) {
        pad[i] ^= key[i];
    }

    bambu_sha256_init(&context);
    bambu_sha256_update(&context, pad, sizeof(pad));
    bambu_sha256_update(&context, inner_hash, sizeof(inner_hash));
    bambu_sha256_final(&context, out);
}

void bambu_derive_keys_from_uid(const uint8_t* uid, size_t uid_len, MfClassicDeviceKeys* keys) {
    static const uint8_t master_key[16] = {
        0x9A,
        0x75,
        0x9C,
        0xF2,
        0xC4,
        0xF7,
        0xCA,
        0xFF,
        0x22,
        0x2C,
        0xB9,
        0x76,
        0x9B,
        0x41,
        0xBC,
        0x96,
    };
    static const uint8_t hkdf_context[] = {'R', 'F', 'I', 'D', '-', 'A', '\0'};
    static const size_t sector_count = 16;
    static const size_t key_size = sizeof(MfClassicKey);

    // Fully initialises *keys, so callers may hand it uninitialised storage.
    memset(keys, 0, sizeof(*keys));

    uint8_t prk[32];
    bambu_hmac_sha256(master_key, sizeof(master_key), uid, uid_len, prk);

    uint8_t key_material[16 * sizeof(MfClassicKey)] = {0};
    uint8_t t[32] = {0};
    size_t t_len = 0;
    uint8_t hmac_input[32 + sizeof(hkdf_context) + 1];
    size_t generated = 0;
    uint8_t counter = 1;

    while(generated < sizeof(key_material)) {
        size_t input_len = 0;
        if(t_len > 0) {
            memcpy(hmac_input, t, t_len);
            input_len = t_len;
        }
        memcpy(&hmac_input[input_len], hkdf_context, sizeof(hkdf_context));
        input_len += sizeof(hkdf_context);
        hmac_input[input_len++] = counter++;

        bambu_hmac_sha256(prk, sizeof(prk), hmac_input, input_len, t);
        t_len = sizeof(t);

        size_t chunk_len = sizeof(t);
        if(chunk_len > sizeof(key_material) - generated) {
            chunk_len = sizeof(key_material) - generated;
        }
        memcpy(&key_material[generated], t, chunk_len);
        generated += chunk_len;
    }

    // Key A only — do not restore the key B assignment. Bambu tags carry an
    // all-zero key B (RFID-Tag-Guide, BambuLabRfid.md), so no derived key can
    // match it; and the trailers' 87 87 87 access bits leave every block this
    // plugin parses readable with key A, so any key B entry — derived, guessed
    // or known — buys nothing and costs an auth attempt per block.
    for(size_t sector = 0; sector < sector_count; sector++) {
        const uint8_t* sector_key = &key_material[sector * key_size];
        memcpy(keys->key_a[sector].data, sector_key, key_size);
        FURI_BIT_SET(keys->key_a_mask, sector);
    }
}
