// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <notification/notification.h>

#include "wifi/esp_at.h"
#include "helpers/flock_db.h"
#include "helpers/flock_ble.h"
#include "gpio_remap_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VALKYRIEDEFLOCK_MAX_HITS 32

typedef enum {
    ValkyrieDeFlockSourceWifi,
    ValkyrieDeFlockSourceBle,
} ValkyrieDeFlockSource;

typedef struct {
    bool used;
    uint8_t mac[6];
    bool have_ssid;
    char ssid[33];
    char ble_name[32];
    FlockConfidence confidence;
    FlockDevClass dev_class;
    ValkyrieDeFlockSource source;
    int8_t rssi;
    uint8_t channel;
    uint32_t last_seen_tick;
    uint32_t first_seen_tick;
    uint16_t sightings;
} ValkyrieDeFlockHit;

typedef enum {
    ValkyrieDeFlockStateEsp32Check,
    ValkyrieDeFlockStateEsp32NotFound,
    ValkyrieDeFlockStateConnectSettings,
    ValkyrieDeFlockStateScanning,
    ValkyrieDeFlockStatePaused,
    ValkyrieDeFlockStateDetail,
    ValkyrieDeFlockStateAbout,
} ValkyrieDeFlockAppState;

typedef enum {
    ValkyrieDeFlockModeWifiProbe,
    ValkyrieDeFlockModeWifiBeacon,
    ValkyrieDeFlockModeBleFlock,
} ValkyrieDeFlockScanMode;

typedef struct {
    Gui* gui;
    NotificationApp* notifications;
    ViewPort* view_port;
    FuriMessageQueue* event_queue;
    FuriTimer* timer;

    EspAt* esp_at;
    FuriHalSerialId serial_id;
    size_t pin_option_index;

    ValkyrieDeFlockAppState state;
    bool esp32_probe_ok;
    uint32_t esp32_check_start_tick;
    bool esp32_check_focus_settings;

    bool esp32_probe_tried_alt;
    ValkyrieDeFlockScanMode scan_mode;
    uint32_t mode_started_tick;

    ValkyrieDeFlockHit hits[VALKYRIEDEFLOCK_MAX_HITS];
    uint16_t hit_count;
    uint16_t selected_hit;
    uint16_t list_offset;

    uint32_t wifi_lines_seen;
    uint32_t ble_lines_seen;

    EspAtMsg rx_msg;
} ValkyrieDeFlockApp;

#ifdef __cplusplus
}
#endif
