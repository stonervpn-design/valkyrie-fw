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
#define CU_CMD_HF14A_SET_ANTI_COLL_DATA 4001 // req = HF14A_SCAN payload; ok=SUCCESS
#define CU_CMD_EM410X_SET_EMU_ID       5000 // req id[5] (active slot must be EM410x); ok=SUCCESS
#define CU_CMD_EM410X_WRITE_TO_T55XX   3001 // req id[5]|new_key[4]|old_keys[4]xN; writes a T5577

// --- Hitag2 (fork-only cmds; verified Task 8) ---
#define CU_CMD_LF_HITAG2_READ         3034 // req pwd[4]; out 32B (8 pages); ok=LF_TAG_OK
#define CU_CMD_LF_HITAG2_CRYPTO_READ  3045 // req key[6]; out 32B; ok=LF_TAG_OK
#define CU_CMD_LF_HITAG2_CRACK        3047 // req {nR}{aR}[8]; out 32B; ok=LF_TAG_OK
#define CU_STATUS_LF_TAG_NO_FOUND 0x41u    // read/crack fail (+ fail_stage/uid payload)

#define CU_STATUS_HF_TAG_OK 0x00u
#define CU_STATUS_LF_TAG_OK 0x40u

#define CU_TAG_SENSE_LF 1
#define CU_TAG_SENSE_HF 2

#define CU_TAG_TYPE_EM410X      100
#define CU_TAG_TYPE_MIFARE_1024 1001 // UID-level 14443-A carrier (fork read-replay uses this)
#define CU_TAG_TYPE_NTAG_215    1101 // UID-level NTAG carrier
