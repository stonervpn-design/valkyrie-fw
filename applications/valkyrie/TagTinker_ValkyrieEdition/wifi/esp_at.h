#pragma once

// Shared ESP-AT line transport for Valkyrie ESP32 FAPs.
// One canonical implementation (replaces the 12 copy-pasted esp_at.c variants).
// Lower UART layer handling (Expansion-disable before acquire, full-FIFO-drain ISR
// with a bit-masked event test, worker-thread line assembly) lives in esp_at.c.
//
// Per-app line size: override ESP_AT_LINE_MAX before this header is reached (via the
// app's application.fam `cdefines`, e.g. cdefines=["ESP_AT_LINE_MAX=6200"]) for apps
// that carry large HTTP/JSON lines; otherwise the 256-byte default applies.

#include <furi_hal_serial.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef ESP_AT_LINE_MAX
#define ESP_AT_LINE_MAX 6200
#endif

#ifndef ESP_AT_QUEUE_DEPTH
#define ESP_AT_QUEUE_DEPTH 2
#endif

typedef struct {
    char line[ESP_AT_LINE_MAX];
} EspAtMsg;

typedef struct EspAt EspAt;

// Core: acquire the serial (disabling the Expansion service first), start the RX
// worker, and expose line-at-a-time receive + AT-command send.
EspAt* esp_at_alloc(FuriHalSerialId serial_id, uint32_t baud_rate);
void esp_at_free(EspAt* esp_at);
void esp_at_send(EspAt* esp_at, const char* command); // appends \r\n
bool esp_at_receive(EspAt* esp_at, EspAtMsg* msg, uint32_t timeout_ms);

// Baud change (waits for TX drain first).
void esp_at_set_baud(EspAt* esp_at, uint32_t baud_rate);

// Drop any buffered RX and reset the line assembler (bounded ~200ms).
void esp_at_flush_rx(EspAt* esp_at);

// Side raw-capture stream: mirrors every RX byte while enabled (for packet dumps).
void esp_at_raw_capture_start(EspAt* esp_at);
size_t esp_at_raw_capture_read(EspAt* esp_at, uint8_t* out, size_t out_capacity, uint32_t timeout_ms);

// Raw byte mode: suspend line parsing and read raw bytes directly (binary transfers).
void esp_at_begin_raw(EspAt* esp_at);
size_t esp_at_read_raw(EspAt* esp_at, uint8_t* buf, size_t len, uint32_t timeout_ms);
void esp_at_end_raw(EspAt* esp_at);

// Arm: when a parsed line starts with `line_prefix`, auto-switch into raw mode after it.
void esp_at_arm_raw_trigger(EspAt* esp_at, const char* line_prefix);
void esp_at_disarm_raw_trigger(EspAt* esp_at);
