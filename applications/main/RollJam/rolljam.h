#pragma once

#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/scene_manager.h>
#include <gui/modules/submenu.h>
#include <gui/modules/popup.h>
#include <gui/modules/variable_item_list.h>
#include <gui/modules/widget.h>
#include <gui/modules/dialog_ex.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>
#include <stdlib.h>
#include <string.h>
#include <lib/subghz/devices/devices.h>

#define TAG "RollJam"

#define RAW_SIGNAL_MAX_SIZE 4096
#define ROLLJAM_PWN_MAX     5

// RollBack: one sample of this duration (us) is written between frames in the
// combined RB_*.sub. Stock Flipper plays it as a ~30 ms inter-frame gap; our
// loader splits the captured sequence back into discrete frames on it.
#define RB_GAP_SENTINEL     30000

typedef enum {
    FreqIndex_300_00 = 0,
    FreqIndex_303_87,
    FreqIndex_315_00,
    FreqIndex_318_00,
    FreqIndex_390_00,
    FreqIndex_433_07,
    FreqIndex_433_92,
    FreqIndex_434_42,
    FreqIndex_438_90,
    FreqIndex_868_35,
    FreqIndex_915_00,
    FreqIndex_COUNT,
} FreqIndex;

extern const uint32_t freq_values[];
extern const char* freq_names[];

typedef enum {
    ModIndex_AM650 = 0,
    ModIndex_AM270,
    ModIndex_FM238,
    ModIndex_FM476,
    ModIndex_COUNT,
} ModIndex;

extern const char* mod_names[];

typedef enum {
    JamOffIndex_100k = 0,
    JamOffIndex_150k,
    JamOffIndex_200k,
    JamOffIndex_300k,
    JamOffIndex_500k,
    JamOffIndex_700k,
    JamOffIndex_1000k,
    JamOffIndex_COUNT,
} JamOffIndex;

extern const uint32_t jam_offset_values[];
extern const char* jam_offset_names[];

typedef enum {
    HwIndex_CC1101 = 0,    // generic external CC1101 on the standard pinout (CS PA4,
                           // SCK PB3, MISO PA6, MOSI PA7, GDO0 PB2)
    HwIndex_BFFB,          // JustCallMeKoko BFFB v2 — 400MHz CC1101 on the Flipper SPI
                           // bus (set the upper switch to 400MHz / CC1101). Bare chip.
    HwIndex_Pingequa,      // pingequa 2-in-1 RF module — CC1101 (CS PA4) + nRF24 sharing
                           // the SPI bus; firmware drives the CC1101 CS. Bare chip.
    HwIndex_AIO,           // 3-in-1 AIO v1.4 (ESP32 + CC1101 + nRF24) — CC1101 on the
                           // standard Flipper ext pinout. Bare chip.
    HwIndex_FluxCapacitor, // Rabbit-Labs Flux Capacitor: E07-433M20S (CC1101 + PA/LNA),
                           // module TX_EN brought out to PC3 (asserted high for TX)
    HwIndex_Horizon,       // Pingequa Horizon 433 Pro: same E07-433M20S PA/LNA. Uses the
                           // same PC3 = TX_EN amp model as the Flux Cap (both are E07).
                           // If this unit auto-switches its PA, driving PC3 is harmless.
    HwIndex_COUNT,
} HwIndex;

extern const char* hw_names[];

// External module PA control (TX_EN on PC3). Auto = use the selected board's
// default (on for amp modules: Horizon, Flux Cap, Pingequa high-gain). On/Off
// force the PA line regardless of board, so any CC1101 module with a PA works.
typedef enum {
    ExtPa_Auto = 0,
    ExtPa_On,
    ExtPa_Off,
    ExtPa_COUNT,
} ExtPaIndex;

extern const char* ext_pa_names[];

// Resolve whether the external module PA (TX_EN/PC3) should be driven high for
// TX & jam: the Ext PA override wins, otherwise the selected board's default.
bool rolljam_pa_enabled(HwIndex hw, ExtPaIndex pa);

// Which attack the app runs.
typedef enum {
    AttackMode_RollJam = 0, // jam + capture 2 codes + replay the 1st
    AttackMode_RollingPwn, // capture N consecutive codes, replay them in order
    AttackMode_RollBack, // capture N consecutive, replay w/ order+repeat, re-fire, save/load
    AttackMode_COUNT,
} AttackMode;

extern const char* attack_mode_names[];

// Which CC1101 performs RX capture / replay TX. The jammer always runs on the
// other radio, so these are never the same chip at once.
typedef enum {
    CapRadio_Internal = 0,
    CapRadio_External,
    CapRadio_COUNT,
} CapRadioIndex;

extern const char* cap_radio_names[];

// How many consecutive codes RollingPWN captures before replaying.
typedef enum {
    PwnCountIndex_2 = 0,
    PwnCountIndex_3,
    PwnCountIndex_4,
    PwnCountIndex_5,
    PwnCountIndex_COUNT,
} PwnCountIndex;

extern const uint8_t pwn_count_values[];
extern const char* pwn_count_names[];

// Per-code TX redundancy. Each captured code is re-transmitted this many times
// back-to-back on replay (a real fob press sends 4-8 identical frames, which the
// receiver dedups on counter), so a single missed/collided frame no longer
// breaks a RollingPWN / RollBack sequence. Default 3.
typedef enum {
    BurstIndex_1 = 0,
    BurstIndex_2,
    BurstIndex_3,
    BurstIndex_4,
    BurstIndex_5,
    BurstIndex_COUNT,
} BurstIndex;

extern const uint8_t burst_values[];
extern const char* burst_names[];

// Inter-code replay gap (ms) between consecutive codes of a sequence. Lets the
// operator match a specific receiver's resync timing window. Default 40 ms.
typedef enum {
    GapIndex_10 = 0,
    GapIndex_20,
    GapIndex_40,
    GapIndex_60,
    GapIndex_100,
    GapIndex_150,
    GapIndex_COUNT,
} GapIndex;

extern const uint32_t gap_values[];
extern const char* gap_names[];

// Continuous RollJam: after the first replay, keep jamming and roll the held
// code forward on every further press, for repeated entry. Default Off.
typedef enum {
    ContIndex_Off = 0,
    ContIndex_On,
    ContIndex_COUNT,
} ContIndex;

extern const char* cont_names[];

// RollBack replay order: forward (capture order) or reversed. Different
// receivers resync on one or the other.
typedef enum {
    RBOrder_Forward = 0,
    RBOrder_Reverse,
    RBOrder_COUNT,
} RollBackOrderIndex;

extern const char* rb_order_names[];

// RollBack: how many times the whole sequence is replayed back-to-back.
typedef enum {
    RBRepeat_1 = 0,
    RBRepeat_2,
    RBRepeat_3,
    RBRepeat_4,
    RBRepeat_5,
    RBRepeat_COUNT,
} RollBackRepeatIndex;

extern const uint8_t rb_repeat_values[];
extern const char* rb_repeat_names[];

typedef enum {
    RollJamSceneMenu,
    RollJamSceneAttackPhase1,
    RollJamSceneAttackPhase2,
    RollJamSceneAttackPhase3,
    RollJamSceneResult,
    RollJamSceneRollingPwnCapture,
    RollJamSceneRollingPwnReplay,
    RollJamSceneRollBackCapture,
    RollJamSceneRollBackReplay,
    RollJamSceneContinuous,
    RollJamSceneCount,
} RollJamScene;

typedef enum {
    RollJamViewVarItemList,
    RollJamViewWidget,
    RollJamViewDialogEx,
    RollJamViewPopup,
} RollJamView;

typedef enum {
    RollJamEventStartAttack = 100,
    RollJamEventSignalCaptured,
    RollJamEventPhase3Done,
    RollJamEventReplayNow,
    RollJamEventSaveSignal,
    RollJamEventBack,
    RollJamEventPwnCaptured,
    RollJamEventPwnReplayDone,
    RollJamEventRollBackCaptured,
    RollJamEventRollBackReplayDone,
    RollJamEventReFire,
    RollJamEventLoad,
    RollJamEventContinuousCaptured,
} RollJamEvent;

typedef struct {
    int16_t data[RAW_SIGNAL_MAX_SIZE];
    size_t size;
    bool valid;
} RawSignal;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    NotificationApp* notification;
    Storage* storage;

    VariableItemList* var_item_list;
    Widget* widget;
    DialogEx* dialog_ex;
    Popup* popup;

    FreqIndex freq_index;
    ModIndex mod_index;
    JamOffIndex jam_offset_index;
    HwIndex hw_index;
    ExtPaIndex ext_pa_index;
    AttackMode attack_mode;
    CapRadioIndex cap_radio_index;
    PwnCountIndex pwn_count_index;
    RollBackOrderIndex rb_order_index;
    RollBackRepeatIndex rb_repeat_index;
    BurstIndex burst_index;
    GapIndex gap_index;
    ContIndex cont_index;
    uint8_t  tx_burst;   // resolved per-code TX repeats (burst_values[burst_index])
    uint32_t tx_gap_ms;  // resolved inter-code replay gap  (gap_values[gap_index])
    uint8_t rb_hold_slot; // which captured frame is the re-usable "held" unlock
    uint32_t frequency;
    uint32_t jam_frequency;
    uint32_t jam_offset_hz;

    RawSignal signal_first;
    RawSignal signal_second;

    // RollingPWN sequence buffer (heap, ROLLJAM_PWN_MAX slots).
    RawSignal* pwn_seq;
    uint8_t pwn_target; // how many consecutive codes to capture
    uint8_t pwn_captured; // how many captured so far

    // Decode-verify: each captured code run through the subghz protocol
    // decoders so the operator can confirm protocol + counter continuity
    // before replaying. Slot-indexed; RollJam uses 0 = first, 1 = second.
    char     decode_info[ROLLJAM_PWN_MAX][40];
    uint32_t decode_cnt[ROLLJAM_PWN_MAX];
    bool     decode_has_cnt[ROLLJAM_PWN_MAX];

    // Selected RX/TX radio for capture + replay (resolved on attack start).
    const SubGhzDevice* radio_device;
    bool radio_is_external;

    bool jamming_active;
    FuriThread* jam_thread;
    volatile bool jam_thread_running;
    volatile bool int_jam_active; // internal-radio jammer (when capture=External)

    volatile bool raw_capture_active;

} RollJamApp;
