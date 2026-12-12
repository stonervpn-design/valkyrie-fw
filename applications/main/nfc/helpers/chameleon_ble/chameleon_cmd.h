#pragma once
// Chameleon Ultra command IDs and response layouts.
// Authority: the user's cu-build fork, firmware/application/src/data_cmd.h and
// the cmd_processor_* handlers in app_cmd.c. Each constant is verified against
// that source when first used by a task; do not add unverified IDs.

#define CU_STATUS_SUCCESS 0x0068u

// --- status / slots (verified Task 3) ---
#define CU_CMD_CHANGE_DEVICE_MODE     1001 // req {u8 1=reader,0=emulate}
#define CU_CMD_GET_DEVICE_MODE        1002 // resp {u8 is_reader}
#define CU_CMD_SET_ACTIVE_SLOT        1003 // req {u8 slot}
#define CU_CMD_SET_SLOT_TAG_TYPE      1004 // req {u8 slot, u16 tag_type BE}
#define CU_CMD_SET_SLOT_ENABLE        1006 // req {u8 slot, u8 sense, u8 enable}
#define CU_CMD_SLOT_DATA_CONFIG_SAVE  1009 // req {} -> persist slot config
#define CU_CMD_GET_ACTIVE_SLOT        1018 // resp {u8 slot}
#define CU_CMD_GET_SLOT_INFO          1019 // resp [8]{u16 hf BE, u16 lf BE}
#define CU_CMD_GET_ENABLED_SLOTS      1023 // resp [8]{u8 hf, u8 lf}
#define CU_CMD_GET_BATTERY_INFO       1025 // resp {u16 mV BE, u8 percent}
#define CU_CMD_GET_DEVICE_MODEL       1033 // resp {u8 device_type}
#define CU_CMD_GET_APP_VERSION        1000 // resp {u8 major, u8 minor}
#define CU_CMD_GET_BLE_PAIRING_ENABLE 1036 // resp {u8 enabled}

// --- read -> slot (verified Task 5) ---
#define CU_CMD_HF14A_SCAN              2000 // resp uidlen|uid|atqa[2]|sak|atslen|ats; ok=HF_TAG_OK
#define CU_CMD_EM410X_SCAN             3000 // resp tagtype[2 BE]|id[5]; ok=LF_TAG_OK
// LF_SEARCH sweeps every LF decoder (Indala/FDX-B/HID/ioProx/PAC/Viking/
// Jablotron/EM410x) and returns the first hit: tagtype[2 BE]|id[...]; ok=LF_TAG_OK.
#define CU_CMD_LF_SEARCH               3033
// Per-type LF emulator loaders (payload = that type's id bytes).
#define CU_CMD_HIDPROX_SET_EMU_ID      5002
#define CU_CMD_VIKING_SET_EMU_ID       5004
#define CU_CMD_PAC_SET_EMU_ID          5006
#define CU_CMD_IOPROX_SET_EMU_ID       5008
#define CU_CMD_JABLOTRON_SET_EMU_ID    5010
#define CU_CMD_INDALA_SET_EMU_ID       5014
#define CU_CMD_FDXB_SET_EMU_ID         5016
#define CU_CMD_HF14A_SET_ANTI_COLL_DATA 4001 // req = HF14A_SCAN payload; ok=SUCCESS
#define CU_CMD_EM410X_SET_EMU_ID       5000 // req id[5] (active slot must be EM410x); ok=SUCCESS
#define CU_CMD_EM410X_WRITE_TO_T55XX   3001 // req id[5]|new_key[4]|old_keys[4]xN; writes a T5577

// --- Hitag2 (fork-only cmds; verified Task 8) ---
#define CU_CMD_LF_HITAG2_READ         3034 // req pwd[4]; out 32B (8 pages); ok=LF_TAG_OK
#define CU_CMD_LF_HITAG2_CRYPTO_READ  3045 // req key[6]; out 32B; ok=LF_TAG_OK
#define CU_CMD_LF_HITAG2_CRACK        3047 // req {nR}{aR}[8]; out 32B; ok=LF_TAG_OK
#define CU_CMD_HITAG2_SET_EMU_ID      5018 // req 32B (8 pages); loads the emulated Hitag2
#define CU_CMD_HITAG2_GET_NONCES      5020 // resp n(1)+n*8 {nR}{aR} captured while emulating
#define CU_CMD_HITAG2_CLEAR_NONCES    5021 // req none; clears the captured-nonce log
#define CU_STATUS_LF_TAG_NO_FOUND 0x41u    // read/crack fail (+ fail_stage/uid payload)

#define CU_STATUS_HF_TAG_OK 0x00u
#define CU_STATUS_LF_TAG_OK 0x40u

#define CU_TAG_SENSE_LF 1
#define CU_TAG_SENSE_HF 2

#define CU_TAG_TYPE_EM410X      100
#define CU_TAG_TYPE_FDXB        105
#define CU_TAG_TYPE_PAC         150
#define CU_TAG_TYPE_VIKING      170
#define CU_TAG_TYPE_JABLOTRON   180
#define CU_TAG_TYPE_HID_PROX    200
#define CU_TAG_TYPE_IOPROX      201
#define CU_TAG_TYPE_INDALA      311
#define CU_TAG_TYPE_MIFARE_MINI 1000
#define CU_TAG_TYPE_MIFARE_1024 1001 // UID-level 14443-A carrier (fork read-replay uses this)
#define CU_TAG_TYPE_MIFARE_2048 1002
#define CU_TAG_TYPE_MIFARE_4096 1003
#define CU_TAG_TYPE_NTAG_213    1100
#define CU_TAG_TYPE_NTAG_215    1101 // UID-level NTAG carrier
#define CU_TAG_TYPE_NTAG_216    1102
#define CU_TAG_TYPE_MF0ICU1     1103 // Ultralight
#define CU_TAG_TYPE_HITAG2      400  // LF Hitag2 (emulate UID to capture car nonces)

// --- MIFARE Classic crack + dump (verified against cu-build app_cmd.c) ---
// CHECK_KEYS_OF_SECTORS: req mask[10] + N*key[6]; mask bit SET = SKIP that key,
//   so an all-zero mask checks A+B for every sector. resp SUCCESS +
//   found[10] + keys[40][2][6] (490B): found bit SET = key recovered.
#define CU_CMD_MF1_CHECK_KEYS_OF_SECTORS 2012
#define CU_CMD_MF1_AUTH_ONE_KEY_BLOCK    2007 // req {u8 type(0x60/0x61), u8 block, key[6]}; ok=HF_TAG_OK
#define CU_CMD_MF1_READ_ONE_BLOCK        2008 // req {u8 type, u8 block, key[6]}; resp 16B; ok=HF_TAG_OK
#define CU_CMD_MF1_WRITE_ONE_BLOCK       2009 // req {u8 type, u8 block, key[6], data[16]}; ok=HF_TAG_OK
#define CU_CMD_MF1_WRITE_EMU_BLOCK_DATA  4000 // req {u8 start_block, data[16]xN}; load emu slot blocks

// --- MFKey reader-key harvest (detection log) ---
#define CU_CMD_MF1_SET_DETECTION_ENABLE  4004 // req {u8 enable}
#define CU_CMD_MF1_GET_DETECTION_COUNT   4005 // resp {u32 count BE}
#define CU_CMD_MF1_GET_DETECTION_LOG     4006 // req {u32 index BE}; resp N*{block,type,uid[4],nt[4],nr[4],ar[4]}

// --- NTAG / Ultralight read ---
#define CU_CMD_HF14A_RAW                 2010 // req {cfg...}; raw 14443-A APDU (page reads via 0x30)

// --- slot manager ---
#define CU_CMD_SET_SLOT_DATA_DEFAULT     1005 // req {u8 slot, u16 tag_type BE}
#define CU_CMD_SET_SLOT_TAG_NICK         1007 // req {u8 slot, u8 sense, name[N]}
#define CU_CMD_GET_SLOT_TAG_NICK         1008 // req {u8 slot, u8 sense}; resp name[N]
#define CU_CMD_DELETE_SLOT_TAG_NICK      1021 // req {u8 slot, u8 sense}
