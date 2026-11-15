#include "keeloq_common.h"

#include <furi.h>

#include <m-array.h>
#include <lib/subghz/subghz_keystore.h>

#define bit(x, n) (((x) >> (n)) & 1)
#define g5(x, a, b, c, d, e) \
    (bit(x, a) + bit(x, b) * 2 + bit(x, c) * 4 + bit(x, d) * 8 + bit(x, e) * 16)

inline uint32_t subghz_protocol_keeloq_common_encrypt(const uint32_t data, const uint64_t key) {
    uint32_t x = data, r;
    for(r = 0; r < 528; r++)
        x = (x >> 1) ^ ((bit(x, 0) ^ bit(x, 16) ^ (uint32_t)bit(key, r & 63) ^
                         bit(KEELOQ_NLF, g5(x, 1, 9, 20, 26, 31)))
                        << 31);
    return x;
}

inline uint32_t subghz_protocol_keeloq_common_decrypt(const uint32_t data, const uint64_t key) {
    uint32_t x = data, r;
    for(r = 0; r < 528; r++)
        x = (x << 1) ^ bit(x, 31) ^ bit(x, 15) ^ (uint32_t)bit(key, (15 - r) & 63) ^
            bit(KEELOQ_NLF, g5(x, 0, 8, 19, 25, 30));
    return x;
}

/* ---- Doctor-ported manufacturer learning schemes (decode-side) ------------ *
 * From thedoctorz/doctor-firmware: ERREKA(12), PUJOL(13), JCM_GEN2(16),
 * STAGNOLI(17), TELCOMA table(18/19). Key derivation only; all route through the
 * standard subghz_protocol_keeloq_common_decrypt above and NEVER use the AERF
 * nl_extend path, so Valkyrie's validated AERF implementation is left untouched. */
static inline uint32_t subghz_protocol_keeloq_common_word_rotate16(uint32_t v) {
    return (v >> 16) | (v << 16);
}

static inline uint64_t subghz_protocol_keeloq_common_bytes_to_key(const uint8_t b[8]) {
    uint64_t v = 0;
    for(uint8_t i = 8; i > 0; i--) {
        v = (v << 8) | b[i - 1];
    }
    return v;
}

uint64_t
    subghz_protocol_keeloq_common_learning_erreka(uint32_t data, uint32_t mix, const uint64_t key) {
    uint32_t d = data & 0x0FFFFFFFu;
    uint32_t k1 = subghz_protocol_keeloq_common_decrypt(d | 0x20000000u, key);
    uint32_t r4 = mix >> 4;
    uint32_t r1 = (mix << 4) & 0xF000F000u;
    r4 = (r4 & 0x0F000F00u) | r1;
    uint32_t r5 = mix & 0x00FF00FFu;
    uint32_t x = r4 | r5;
    x |= 0x60000000u;
    uint32_t k2 = subghz_protocol_keeloq_common_decrypt(x, key);
    return ((uint64_t)k2 << 32) | k1;
}

uint64_t subghz_protocol_keeloq_common_learning_pujol(uint32_t data, const uint64_t key) {
    uint32_t d = data & 0x0FFFFFFFu;
    uint32_t w1 = subghz_protocol_keeloq_common_decrypt(d | 0x20000000u, key);
    uint32_t w2 = subghz_protocol_keeloq_common_decrypt(d | 0x60000000u, key);
    uint32_t k1 = subghz_protocol_keeloq_common_word_rotate16(w1);
    uint32_t k2 = subghz_protocol_keeloq_common_word_rotate16(w2);
    return ((uint64_t)k2 << 32) | k1;
}

uint64_t subghz_protocol_keeloq_common_learning_jcm_gen2(
    uint32_t data,
    uint8_t btn,
    const uint64_t key) {
    uint8_t k[8];
    for(uint8_t i = 0; i < 8; i++) {
        k[i] = (uint8_t)(key >> (8u * i));
    }

    const uint8_t b0 = (uint8_t)data;
    const uint8_t b1 = (uint8_t)(data >> 8);
    const uint32_t hi = data >> 16;

    k[0] ^= b0;
    k[6] ^= (uint8_t)(((data << 4) & 0xFF0u) | (b0 >> 4));
    const uint8_t mix = (uint8_t)((uint8_t)((btn << 4) | (btn >> 4)) + k[2]);
    k[2] = mix;
    k[5] = (uint8_t)(k[5] - 1u - btn);
    k[4] ^= b1;

    const uint8_t k7 = k[7];
    const uint8_t k4 = k[4];

    const uint32_t seed = (uint8_t)(btn ^ (uint8_t)(((hi << 4) & 0xFF0u) | ((hi >> 4) & 0x0Fu))) |
                          ((uint32_t)(uint8_t)~b0 << 8) |
                          ((uint32_t)(uint8_t)(b1 ^ ((data >> 24) & 0x0Fu)) << 16) |
                          ((uint32_t)(uint8_t)(((data >> 4) & 0xFF0u) | (b1 >> 4)) << 24);

    const uint32_t d =
        subghz_protocol_keeloq_common_decrypt(seed, subghz_protocol_keeloq_common_bytes_to_key(k));

    uint8_t o[8];
    o[0] = (uint8_t)(d >> 24);
    o[1] = (uint8_t)(((d & 0x0Fu) << 4) | ((d >> 4) & 0x0Fu));
    o[2] = (uint8_t)(mix + (uint8_t)(((d >> 4) & 0xFF0u) | ((d >> 12) & 0x0Fu)));
    o[3] = (uint8_t)(d >> 8);
    o[4] = (uint8_t)((uint8_t)(d >> 24) + k4 + 1u);
    o[5] = (uint8_t)(d >> 16);
    o[6] = (uint8_t)~d;
    o[7] = (uint8_t)((uint8_t)(d >> 16) + k7);

    return subghz_protocol_keeloq_common_bytes_to_key(o);
}

uint64_t subghz_protocol_keeloq_common_learning_stagnoli(uint32_t data, const uint64_t key) {
    const uint32_t fix = (data & 0x0FFFFFFFu) | 0xA0000000u;
    return (((uint64_t)(fix ^ (uint32_t)(key >> 32u))) << 32) | (fix ^ (uint32_t)key);
}

uint64_t
    subghz_protocol_keeloq_common_learning_telcoma_table(uint32_t data, const uint32_t table[4]) {
    uint32_t x = data & 0x0FFFFFFFu;

    for(uint8_t i = 0; i < 32; i++) {
        x ^= table[x & 3u];
        x = (x << 1) | (x >> 31);
    }
    const uint32_t k1 = x;

    for(uint8_t i = 0; i < 32; i++) {
        x ^= table[x & 3u];
        x = (x << 1) | (x >> 31);
    }

    return ((uint64_t)k1 << 32) | x;
}

bool subghz_protocol_keeloq_common_get_telcoma_table(SubGhzKeystore* keystore, uint32_t table[4]) {
    bool got_hi = false;
    bool got_lo = false;
    for
        M_EACH(entry, *subghz_keystore_get_data(keystore), SubGhzKeyArray_t) {
            if(entry->type == KEELOQ_LEARNING_TELCOMA_TABLE_HI) {
                table[0] = (uint32_t)(entry->key >> 32);
                table[1] = (uint32_t)entry->key;
                got_hi = true;
            } else if(entry->type == KEELOQ_LEARNING_TELCOMA_TABLE_LO) {
                table[2] = (uint32_t)(entry->key >> 32);
                table[3] = (uint32_t)entry->key;
                got_lo = true;
            }
        }
    return got_hi && got_lo;
}

inline uint64_t subghz_protocol_keeloq_common_normal_learning(uint32_t data, const uint64_t key) {
    uint32_t k1, k2;

    data &= 0x0FFFFFFF;
    data |= 0x20000000;
    k1 = subghz_protocol_keeloq_common_decrypt(data, key);

    data &= 0x0FFFFFFF;
    data |= 0x60000000;
    k2 = subghz_protocol_keeloq_common_decrypt(data, key);

    return ((uint64_t)k2 << 32) | k1;
}

inline uint64_t subghz_protocol_keeloq_common_secure_learning(
    uint32_t data,
    uint32_t seed,
    const uint64_t key) {
    uint32_t k1, k2;

    data &= 0x0FFFFFFF;
    k1 = subghz_protocol_keeloq_common_decrypt(data, key);
    k2 = subghz_protocol_keeloq_common_decrypt(seed, key);

    return ((uint64_t)k1 << 32) | k2;
}

inline uint64_t
    subghz_protocol_keeloq_common_magic_xor_type1_learning(uint32_t data, uint64_t xor) {
    data &= 0x0FFFFFFF;
    return (((uint64_t)data << 32) | data) ^ xor;
}

inline uint64_t
    subghz_protocol_keeloq_common_faac_learning(const uint32_t seed, const uint64_t key) {
    uint16_t hs = seed >> 16;
    const uint16_t ending = 0x544D;
    uint32_t lsb = (uint32_t)hs << 16 | ending;
    uint64_t man = (uint64_t)subghz_protocol_keeloq_common_encrypt(seed, key) << 32 |
                   subghz_protocol_keeloq_common_encrypt(lsb, key);
    return man;
}

inline uint64_t
    subghz_protocol_keeloq_common_magic_serial_type1_learning(uint32_t data, uint64_t man) {
    return (man & 0xFFFFFFFF) | ((uint64_t)data << 40) |
           ((uint64_t)(((data & 0xff) + ((data >> 8) & 0xFF)) & 0xFF) << 32);
}

inline uint64_t
    subghz_protocol_keeloq_common_magic_serial_type2_learning(uint32_t data, uint64_t man) {
    uint8_t* p = (uint8_t*)&data;
    uint8_t* m = (uint8_t*)&man;
    m[7] = p[0];
    m[6] = p[1];
    m[5] = p[2];
    m[4] = p[3];
    return man;
}

inline uint64_t
    subghz_protocol_keeloq_common_magic_serial_type3_learning(uint32_t data, uint64_t man) {
    return (man & 0xFFFFFFFFFF000000) | (data & 0xFFFFFF);
}


/* ---- AERF (type 14) manufacturer derivation (JCM-family manufacturer_nl_extend) ----
 * Explicit shift guards (n>=32 -> 0) match the ARM target AND KeeLoq-RX kl_crack.py
 * (NOT x86 mask-mod-32), so host and device agree. See
 * claude/KEELOQ_AERF_JCM_DECODER_REVIEW.md for why the raw decompiled shifts were unsafe. */
static uint32_t keeloq_common_nl_extend(uint32_t x, uint32_t k_lo, uint32_t k_hi, uint32_t outer_limit) {
    uint32_t r5 = 0u;
    while(r5 != outer_limit) {
        if(r5 < 0x210u) {
            uint32_t r7 = ((x >> 15) & 1u) ^ ((x >> 1) | (x << 31));
            uint32_t sh = (15u - r5) & 0x3Fu;
            uint32_t lr = ((32u - sh) >= 32u) ? 0u : (k_hi << (32u - sh));
            uint32_t klo = (sh >= 32u) ? 0u : (k_lo >> sh);
            uint32_t ip = (klo < 32u) ? (((sh - 32u) >= 32u) ? 0u : (k_hi >> (sh - 32u))) : 0u;
            uint32_t r1 = ((klo | lr | ip) & 1u) ^ r7;
            uint32_t t = ((x >> 25) & 1u) + (((x >> 30) & 1u) << 1);
            t = ((x >> 19) & 1u) + (t << 1);
            t = ((x >> 8) & 1u) + (t << 1);
            t = (x & 1u) + (t << 1);
            x = ((KEELOQ_NLF >> (t & 31u)) & 1u) ^ r1;
        }
        r5 += 1u;
    }
    return x;
}

uint64_t subghz_protocol_keeloq_common_learning_aerf(uint32_t fix, const uint64_t key) {
    uint32_t k_lo = (uint32_t)key;
    uint32_t k_hi = (uint32_t)(key >> 32);
    uint32_t d = fix & 0x0FFFFFFFu;
    uint32_t k1 = keeloq_common_nl_extend(d | 0x20000000u, k_lo, k_hi, 0x40u);
    uint32_t k2 = keeloq_common_nl_extend(d | 0x60000000u, k_lo, k_hi, 0x40u);
    return ((uint64_t)k2 << 32) | k1;
}

uint32_t subghz_protocol_keeloq_common_decrypt_aerf(uint32_t hop, uint64_t man, uint32_t outer_limit) {
    return keeloq_common_nl_extend(hop, (uint32_t)man, (uint32_t)(man >> 32), outer_limit);
}
