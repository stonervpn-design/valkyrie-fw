#pragma once

#include "../rolljam.h"

// Decode-verify helpers. Captured RollJam/RollingPWN/RollBack frames are raw
// pulse streams; these run one through the firmware's own Sub-GHz protocol
// decoders so the operator can see WHAT was captured (protocol + rolling
// counter) and judge whether a sequence is genuinely consecutive before
// committing to a replay. Best-effort: an undecodable frame still replays.

// Decode a single RawSignal. Fills `out` (<= out_sz) with a compact
// "<Protocol>" or "<Protocol> Cnt:N" string. When the decoder exposes a
// rolling counter, sets *cnt and *has_cnt. Returns true if anything decoded.
bool rolljam_decode_describe(
    RawSignal* s,
    char* out,
    size_t out_sz,
    uint32_t* cnt,
    bool* has_cnt);

// Decode app->pwn_seq[slot] into app->decode_info/decode_cnt/decode_has_cnt.
void rolljam_decode_slot(RollJamApp* app, uint8_t slot);

// Decode app->signal_first (slot 0) / app->signal_second (slot 1) into the
// same arrays. RollJam uses these two instead of pwn_seq.
void rolljam_decode_rolljam_pair(RollJamApp* app);

// One-line continuity verdict over the captured slots [0 .. pwn_captured-1]:
// "cnt A>B seq OK", "cnt A..B GAP", "cnt A..B DUP!", or "cnt n/a (replay ok)".
void rolljam_decode_sequence_summary(RollJamApp* app, char* out, size_t out_sz);
