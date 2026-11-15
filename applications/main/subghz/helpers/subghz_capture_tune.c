#include "subghz_capture_tune.h"

#include <furi.h>
#include <furi_hal.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TAG "SubGhzCaptureTune"

#define CT_POINTER "/ext/apps_data/valkyrie_companion/capture_sound.txt"
#define CT_VOLUME  0.8f
#define CT_STACK   4096u

static FuriThread* g_thread = NULL;
static volatile bool g_abort = false;

// semitone-in-octave for a note letter (C=0..B=11); -1 for pause/invalid.
static int ct_note_index(char c) {
    if(c >= 'a' && c <= 'z') c = (char)(c - 32);
    switch(c) {
    case 'C': return 0;
    case 'D': return 2;
    case 'E': return 4;
    case 'F': return 5;
    case 'G': return 7;
    case 'A': return 9;
    case 'B': return 11;
    default: return -1;
    }
}

// Interruptible delay (checks the abort flag so a tune can be stopped promptly).
static void ct_delay(uint32_t ms) {
    while(ms && !g_abort) {
        uint32_t step = ms > 20u ? 20u : ms;
        furi_delay_ms(step);
        ms -= step;
    }
}

// Play one FMF/RTTTL token "[dur][note][#][octave][.]" at the given tempo/defaults.
static void ct_play_token(const char* tok, uint32_t bpm, uint32_t dur_def, uint32_t oct_def) {
    const char* p = tok;
    uint32_t dur = 0;
    while(*p >= '0' && *p <= '9') dur = dur * 10u + (uint32_t)(*p++ - '0');
    if(dur == 0) dur = dur_def;

    int idx = ct_note_index(*p);
    bool pause = (idx < 0);
    if(*p) p++;
    int sharp = 0;
    if(*p == '#') {
        sharp = 1;
        p++;
    }
    uint32_t oct = oct_def;
    if(*p >= '0' && *p <= '9') oct = (uint32_t)(*p++ - '0');
    float dots = (*p == '.') ? 1.5f : 1.0f;

    if(bpm == 0) bpm = 120;
    if(dur == 0) dur = 4;
    float note_ms = (60000.0f / (float)bpm) * 4.0f / (float)dur * dots;

    if(pause) {
        ct_delay((uint32_t)note_ms);
    } else {
        int semi = (int)oct * 12 + idx + sharp;
        float freq = 440.0f * powf(2.0f, ((float)semi - 57.0f) / 12.0f); // A4(semi 57)=440Hz
        furi_hal_speaker_start(freq, CT_VOLUME);
        ct_delay((uint32_t)(note_ms * 0.85f));
        furi_hal_speaker_stop();
        ct_delay((uint32_t)(note_ms * 0.15f)); // short gap between notes
    }
}

static int32_t ct_player_thread(void* ctx) {
    char* fmf_path = (char*)ctx;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* ff = flipper_format_file_alloc(storage);
    FuriString* notes = furi_string_alloc();
    FuriString* ftype = furi_string_alloc();
    uint32_t bpm = 120, dur_def = 4, oct_def = 5, ver = 0;
    bool ok = false;

    do {
        if(!flipper_format_file_open_existing(ff, fmf_path)) break;
        if(!flipper_format_read_header(ff, ftype, &ver)) break;
        flipper_format_read_uint32(ff, "BPM", &bpm, 1);
        flipper_format_read_uint32(ff, "Duration", &dur_def, 1);
        flipper_format_read_uint32(ff, "Octave", &oct_def, 1);
        if(!flipper_format_read_string(ff, "Notes", notes)) break;
        ok = true;
    } while(false);
    flipper_format_free(ff);

    if(ok && furi_string_size(notes) > 0 && !g_abort && furi_hal_speaker_acquire(100)) {
        const char* s = furi_string_get_cstr(notes);
        char tok[24];
        size_t ti = 0;
        for(size_t i = 0; !g_abort; i++) {
            char c = s[i];
            if(c == ' ' || c == ',' || c == '\r' || c == '\n' || c == '\0') {
                if(ti > 0) {
                    tok[ti] = 0;
                    ct_play_token(tok, bpm, dur_def, oct_def);
                    ti = 0;
                }
                if(c == '\0') break;
            } else if(ti < sizeof(tok) - 1) {
                tok[ti++] = c;
            }
        }
        furi_hal_speaker_stop();
        furi_hal_speaker_release();
    }

    furi_string_free(notes);
    furi_string_free(ftype);
    furi_record_close(RECORD_STORAGE);
    free(fmf_path);
    return 0;
}

// Join + free a finished player thread.
static void ct_reap(void) {
    if(g_thread && furi_thread_get_state(g_thread) == FuriThreadStateStopped) {
        furi_thread_join(g_thread);
        furi_thread_free(g_thread);
        g_thread = NULL;
    }
}

bool subghz_capture_tune_play(void) {
    ct_reap();
    if(g_thread) return true; // a previous tune is still playing; treat as handled

    Storage* storage = furi_record_open(RECORD_STORAGE);

    // Read the active-tune pointer (first line = path to a .fmf).
    char path[160] = {0};
    bool have = false;
    File* f = storage_file_alloc(storage);
    if(storage_file_open(f, CT_POINTER, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char buf[176];
        uint16_t n = storage_file_read(f, buf, (uint16_t)(sizeof(buf) - 1));
        buf[n] = 0;
        size_t len = 0;
        while(buf[len] && buf[len] != '\r' && buf[len] != '\n') len++;
        while(len > 0 && buf[len - 1] == ' ') len--;
        if(len > 0 && len < sizeof(path)) {
            memcpy(path, buf, len);
            path[len] = 0;
            have = true;
        }
        storage_file_close(f);
    }
    storage_file_free(f);

    // Confirm the referenced .fmf actually exists (else fall back to the beep).
    bool exists = false;
    if(have) {
        File* g = storage_file_alloc(storage);
        if(storage_file_open(g, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
            exists = true;
            storage_file_close(g);
        }
        storage_file_free(g);
    }
    furi_record_close(RECORD_STORAGE);
    if(!exists) return false;

    // Spawn the async player (it owns and frees path_copy).
    size_t plen = strlen(path) + 1;
    char* path_copy = malloc(plen);
    if(!path_copy) return false;
    memcpy(path_copy, path, plen);

    g_abort = false;
    g_thread = furi_thread_alloc_ex("SubGhzCapTune", CT_STACK, ct_player_thread, path_copy);
    if(!g_thread) {
        free(path_copy);
        return false;
    }
    furi_thread_set_priority(g_thread, FuriThreadPriorityNormal);
    furi_thread_start(g_thread);
    return true;
}

void subghz_capture_tune_stop(void) {
    if(g_thread) {
        g_abort = true;
        furi_thread_join(g_thread);
        furi_thread_free(g_thread);
        g_thread = NULL;
    }
    g_abort = false;
}
