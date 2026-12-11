#include "chameleon_frame.h"

uint8_t chameleon_lrc(const uint8_t* b, size_t n) {
    uint32_t sum = 0;
    for(size_t i = 0; i < n; i++) sum += b[i];
    return (uint8_t)((0x100u - (sum & 0xFFu)) & 0xFFu);
}

size_t chameleon_frame_encode(
    uint16_t cmd,
    const uint8_t* data,
    uint16_t len,
    uint8_t* out,
    size_t out_cap) {
    size_t total = (size_t)CHAMELEON_FRAME_OVERHEAD + len; // 9 header + data + 1 data_lrc
    if(!out || out_cap < total) return 0;
    if(len && !data) return 0;

    out[0] = CHAMELEON_SOF;
    out[1] = chameleon_lrc(out, 1);
    out[2] = (uint8_t)(cmd >> 8);
    out[3] = (uint8_t)(cmd & 0xFF);
    out[4] = 0x00; // status: always 0 in a request
    out[5] = 0x00;
    out[6] = (uint8_t)(len >> 8);
    out[7] = (uint8_t)(len & 0xFF);
    out[8] = chameleon_lrc(out, 8);
    for(uint16_t i = 0; i < len; i++) out[9 + i] = data[i];
    out[9 + len] = chameleon_lrc(out, (size_t)9 + len);
    return total;
}

bool chameleon_frame_decode(
    const uint8_t* buf,
    size_t n,
    uint16_t* cmd,
    uint16_t* status,
    const uint8_t** data,
    uint16_t* len) {
    if(!buf || n < CHAMELEON_FRAME_OVERHEAD) return false;
    if(buf[0] != CHAMELEON_SOF) return false;
    if(buf[1] != chameleon_lrc(buf, 1)) return false;
    if(buf[8] != chameleon_lrc(buf, 8)) return false;

    uint16_t dlen = (uint16_t)(((uint16_t)buf[6] << 8) | buf[7]);
    size_t total = (size_t)CHAMELEON_FRAME_OVERHEAD + dlen;
    if(n < total) return false;
    if(buf[9 + dlen] != chameleon_lrc(buf, (size_t)9 + dlen)) return false;

    if(cmd) *cmd = (uint16_t)(((uint16_t)buf[2] << 8) | buf[3]);
    if(status) *status = (uint16_t)(((uint16_t)buf[4] << 8) | buf[5]);
    if(len) *len = dlen;
    if(data) *data = dlen ? &buf[9] : NULL;
    return true;
}
