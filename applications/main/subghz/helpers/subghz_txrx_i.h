#pragma once

#include "subghz_txrx.h"
#include <lib/toolbox/level_duration.h>

/* Max channels the fast hopper keeps an adaptive noise floor for. */
#define SUBGHZ_HOP_FLOOR_MAX 32u

struct SubGhzTxRx {
    SubGhzWorker* worker;

    SubGhzEnvironment* environment;
    SubGhzReceiver* receiver;
    SubGhzProtocolFlag receiver_modulation;
    SubGhzProtocolFlag receiver_exclude;
    SubGhzProtocolDecoderBase* decoder_standalone;
    SubGhzProtocolFlag receiver_filter;
    bool receiver_filter_set;
    SubGhzReceiverCallback receiver_rx_callback;
    void* receiver_rx_context;
    SubGhzReceiverProtocolEnabledCallback receiver_enabled_callback;
    void* receiver_enabled_context;
    /* Rolling capture for Unknown RAW: bounded ring of recent RX samples. */
    LevelDuration* rx_ring;
    size_t rx_ring_cap;
    size_t rx_ring_head;
    size_t rx_ring_count;
    bool rx_ring_wanted;
    bool rx_burst_ready; /* a real burst ended; ring frozen until tick captures it */
    size_t rx_burst_head; /* latched ring end (exclusive) of that burst */
    size_t rx_burst_count; /* latched pair count of that burst */
    SubGhzTransmitter* transmitter;
    SubGhzProtocolDecoderBase* decoder_result;
    FlipperFormat* fff_data;

    SubGhzRadioPreset* preset;
    SubGhzSetting* setting;

    uint8_t hopper_timeout;
    uint8_t hopper_idx_frequency;
    bool is_database_loaded;
    SubGhzHopperState hopper_state;

    uint8_t preset_hopper_timeout;
    size_t preset_hopper_idx;
    SubGhzPresetHopperState preset_hopper_state;

    /* Focused fast adaptive hopper (ported behaviour from doctor-firmware):
     * a dedicated thread hops at ~8ms dwell with a per-channel adaptive noise
     * floor + MAD trigger, replacing the old 100ms scene-tick single-threshold
     * hop. See subghz_txrx.c. */
    FuriThread* hopper_thread;
    FuriMutex* hopper_mutex;
    volatile bool hopper_thread_running;
    float hopper_user_threshold; /* stashed from the scene each tick */
    float hopper_ch_floor[SUBGHZ_HOP_FLOOR_MAX];
    float hopper_ch_mad[SUBGHZ_HOP_FLOOR_MAX];
    bool hopper_ch_floor_valid[SUBGHZ_HOP_FLOOR_MAX];
    float hopper_hold_threshold;
    uint32_t hopper_slot_start;
    uint32_t hopper_quiet_since;
    bool hopper_holding;
    float hopper_level_rssi; /* last measured level, fed to the RSSI display */
    bool hopper_level_valid;

    int32_t frequency_offset;

    SubGhzTxRxState txrx_state;
    SubGhzSpeakerState speaker_state;
    const SubGhzDevice* radio_device;
    SubGhzRadioDeviceType radio_device_type;

    SubGhzTxRxNeedSaveCallback need_save_callback;
    void* need_save_context;

    bool debug_pin_state;

    SubGhzWorker* dual_worker;
    SubGhzReceiver* dual_receiver;
    SubGhzProtocolFlag dual_receiver_modulation;
    FuriMutex* dual_mutex;
    const SubGhzDevice* dual_device;
    FuriString* dual_ext_preset_name;
    uint32_t dual_ext_frequency;
    uint8_t* dual_ext_preset_data;
    size_t dual_ext_preset_data_size;
};
