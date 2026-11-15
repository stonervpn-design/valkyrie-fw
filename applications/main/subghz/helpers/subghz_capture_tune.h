#pragma once

#include <stdbool.h>

/* Capture-tune player (Valkyrie companion feature).
 *
 * The companion Android app converts a clip to a monophonic melody, pushes it as a
 * Flipper Music Format file to /ext/sounds/<name>.fmf, and writes the chosen file's
 * path into /ext/apps_data/valkyrie_companion/capture_sound.txt. On a Sub-GHz capture the
 * receiver plays that tune (asynchronously, on a worker thread) in place of the
 * default capture beep. If no active-tune file is present, the caller falls back to
 * the normal notification. */

/* Start playing the active capture tune asynchronously. Returns true if an active
 * tune file exists and a player was started (the caller should then suppress the
 * default beep and use the no-sound notification variant for LED/vibro); false if
 * there is no active tune (the caller plays the normal notification). */
bool subghz_capture_tune_play(void);

/* Stop any in-progress tune and release its worker thread. Call on receiver exit. */
void subghz_capture_tune_stop(void);
