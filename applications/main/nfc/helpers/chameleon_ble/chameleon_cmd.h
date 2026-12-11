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
