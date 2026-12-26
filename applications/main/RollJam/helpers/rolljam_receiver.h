#pragma once

#include "../rolljam.h"

// Resolve + begin the capture/replay radio (internal or external) per
// app->cap_radio_index. Sets app->radio_device and app->radio_is_external.
void rolljam_radio_open(RollJamApp* app);
void rolljam_radio_close(RollJamApp* app);

// RollJam capture: targets signal_first, then signal_second.
void rolljam_capture_start(RollJamApp* app);
void rolljam_capture_stop(RollJamApp* app);

// RollingPWN capture: targets app->pwn_seq[slot].
void rolljam_pwn_capture_start(RollJamApp* app, uint8_t slot);
// Replay app->pwn_seq[0..pwn_captured-1] back-to-back, in capture order.
void rolljam_pwn_replay(RollJamApp* app);

// RollBack replay: send the captured sequence `repeat` times, each pass in
// capture order (reverse=false) or reversed (reverse=true). Invalid/empty slots
// are skipped.
void rolljam_rollback_replay(RollJamApp* app, bool reverse, uint8_t repeat);

bool rolljam_signal_is_valid(RawSignal* signal);

// RSSI squelch support. Call sample_rssi periodically from the capture scene's
// timer (outside the RX ISR) so is_valid can reject weak noise/ambient; get_rssi
// returns the current peak-hold for on-screen display.
void rolljam_capture_sample_rssi(RollJamApp* app);
float rolljam_capture_get_rssi(void);
// True once the jammer-peak seed window has completed for the current capture.
bool rolljam_capture_seed_ready(void);

// Continuous-capture support (RollingPWN / RollBack multi-slot). The RX stays
// running across the whole N-code sequence; between slots the capture is DISARMED
// so a fob's own multi-frame burst (or the tail of the press being released)
// cannot be recorded into the next slot. set_armed(false) makes the RX ISR ignore
// every edge without touching the current target buffer (safe to decode/clean it);
// retarget points the next edges at a new slot and resets the frame state;
// signal_present reports whether RSSI is currently above the seeded squelch (i.e.
// the fob is actively transmitting) so the scene can wait for release.
void rolljam_capture_set_armed(bool armed);
void rolljam_capture_retarget(RawSignal* target);
bool rolljam_capture_signal_present(void);

void rolljam_signal_cleanup(RawSignal* signal);
void rolljam_transmit_signal(RollJamApp* app, RawSignal* signal);
void rolljam_save_signal(RollJamApp* app, RawSignal* signal);
// Save every captured RollingPWN code as its own numbered .sub.
void rolljam_pwn_save_all(RollJamApp* app);

// Save the RollBack sequence (pwn_seq[0..pwn_captured-1]) as one RB_*.sub, with
// frames separated by a -RB_GAP_SENTINEL silence sample.
void rolljam_rb_save_seq(RollJamApp* app);

// Load a RollBack sequence from an RB_*.sub into pwn_seq, splitting frames on the
// gap sentinel. Sets frequency/mod_index, pwn_captured and rb_hold_slot. Clamps
// to RAW_SIGNAL_MAX_SIZE / ROLLJAM_PWN_MAX. Returns false if no valid frame.
bool rolljam_rb_load_seq(RollJamApp* app, const char* path);
