#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

// Chameleon Ultra BLE/serial frame codec (pure, no Furi deps so it host-tests).
//
// Frame layout (big-endian multi-byte fields):
//   [0] SOF = 0x11
//   [1] lrc1  = LRC(frame[0:1])          (checksum of the SOF alone)
//   [2..3] cmd    (BE)
//   [4..5] status (BE)
//   [6..7] len    (BE, length of data)
//   [8] head_lrc = LRC(frame[0:8])
//   [9 .. 9+len-1] data
//   [9+len] data_lrc = LRC(frame[0:9+len])
//
// LRC(bytes) = (0x100 - (sum(bytes) & 0xFF)) & 0xFF

#define CHAMELEON_SOF 0x11u
#define CHAMELEON_STATUS_SUCCESS 0x0068u
#define CHAMELEON_FRAME_OVERHEAD 10u // header(9) + data_lrc(1)

uint8_t chameleon_lrc(const uint8_t* b, size_t n);

// Encode a command frame into out. Returns total bytes written, or 0 if out_cap
// is too small or len overflows.
size_t chameleon_frame_encode(
    uint16_t cmd,
    const uint8_t* data,
    uint16_t len,
    uint8_t* out,
    size_t out_cap);

// Decode one complete frame from buf[0:n]. Returns true only if the buffer holds
// a single well-formed frame with valid head_lrc and data_lrc. On success the
// out params are filled and *data points into buf (not copied).
bool chameleon_frame_decode(
    const uint8_t* buf,
    size_t n,
    uint16_t* cmd,
    uint16_t* status,
    const uint8_t** data,
    uint16_t* len);
