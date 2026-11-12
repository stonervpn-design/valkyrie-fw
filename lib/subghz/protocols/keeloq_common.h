#pragma once

#include "base.h"

#include <furi.h>

typedef struct SubGhzKeystore SubGhzKeystore;

#define KEELOQ_NLF 0x3A5C742E

#define KEELOQ_LEARNING_UNKNOWN             0u
#define KEELOQ_LEARNING_SIMPLE              1u
#define KEELOQ_LEARNING_NORMAL              2u
#define KEELOQ_LEARNING_SECURE              3u
#define KEELOQ_LEARNING_MAGIC_XOR_TYPE_1    4u
#define KEELOQ_LEARNING_FAAC                5u
#define KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_1 6u
#define KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_2 7u
#define KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_3 8u

#define KEELOQ_LEARNING_SIMPLE_KINGGATES    10u
#define KEELOQ_LEARNING_NORMAL_JAROLIFT     11u
#define KEELOQ_LEARNING_ERREKA              12u
#define KEELOQ_LEARNING_PUJOL               13u
#define KEELOQ_LEARNING_AERF                14u
#define KEELOQ_LEARNING_JCM1G               15u
#define KEELOQ_LEARNING_JCM_GEN2            16u
#define KEELOQ_LEARNING_STAGNOLI            17u
/* Telcoma table-driven learning: the two 64-bit table halves live in the keystore
 * as one TELCOMA_TABLE_HI entry (table[0..1]) and one TELCOMA_TABLE_LO entry
 * (table[2..3]), found by type rather than by name. */
#define KEELOQ_LEARNING_TELCOMA_TABLE_HI    18u
#define KEELOQ_LEARNING_TELCOMA_TABLE_LO    19u

uint32_t subghz_protocol_keeloq_common_encrypt(const uint32_t data, const uint64_t key);

uint32_t subghz_protocol_keeloq_common_decrypt(const uint32_t data, const uint64_t key);

uint64_t subghz_protocol_keeloq_common_normal_learning(uint32_t data, const uint64_t key);

uint64_t
    subghz_protocol_keeloq_common_secure_learning(uint32_t data, uint32_t seed, const uint64_t key);

uint64_t subghz_protocol_keeloq_common_magic_xor_type1_learning(uint32_t data, uint64_t xor);

uint64_t subghz_protocol_keeloq_common_faac_learning(const uint32_t seed, const uint64_t key);

uint64_t subghz_protocol_keeloq_common_magic_serial_type1_learning(uint32_t data, uint64_t man);

uint64_t subghz_protocol_keeloq_common_magic_serial_type2_learning(uint32_t data, uint64_t man);

uint64_t subghz_protocol_keeloq_common_magic_serial_type3_learning(uint32_t data, uint64_t man);

/* AERF (type 14) device-key derivation + nl_extend-based decrypt (JCM family). */
uint64_t subghz_protocol_keeloq_common_learning_aerf(uint32_t fix, const uint64_t key);
uint32_t subghz_protocol_keeloq_common_decrypt_aerf(uint32_t hop, uint64_t man, uint32_t outer_limit);

/* Doctor-ported manufacturer learning schemes (decode-side key derivation only;
 * they use the standard KeeLoq decrypt, independent of the AERF nl_extend path):
 * ERREKA(12), PUJOL(13), JCM_GEN2(16), STAGNOLI(17), TELCOMA table(18/19). */
uint64_t
    subghz_protocol_keeloq_common_learning_erreka(uint32_t data, uint32_t mix, const uint64_t key);
uint64_t subghz_protocol_keeloq_common_learning_pujol(uint32_t data, const uint64_t key);
uint64_t
    subghz_protocol_keeloq_common_learning_jcm_gen2(uint32_t data, uint8_t btn, const uint64_t key);
uint64_t subghz_protocol_keeloq_common_learning_stagnoli(uint32_t data, const uint64_t key);
uint64_t
    subghz_protocol_keeloq_common_learning_telcoma_table(uint32_t data, const uint32_t table[4]);
/* Fills table[0..3] from the keystore's TELCOMA_TABLE_HI/LO entries; true if both found. */
bool subghz_protocol_keeloq_common_get_telcoma_table(SubGhzKeystore* keystore, uint32_t table[4]);
