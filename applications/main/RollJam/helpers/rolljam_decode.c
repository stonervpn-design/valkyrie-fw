#include "rolljam_decode.h"
#include <stdio.h>
#include <lib/subghz/environment.h>
#include <lib/subghz/receiver.h>
#include <lib/subghz/subghz_protocol_registry.h>
#include <lib/subghz/protocols/base.h>

typedef struct {
    SubGhzProtocolDecoderBase* base;
} RjDecodeCtx;

static void rj_decode_rx_cb(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* base,
    void* context) {
    UNUSED(receiver);
    RjDecodeCtx* c = context;
    if(!c->base) c->base = base; // keep the first protocol that decodes
}

// Pull a rolling counter out of a decoder's human-readable string. Flipper
// rolling decoders print it as "Cnt:0x..." or "Cnt:123" in get_string.
static bool rj_parse_cnt(const char* s, uint32_t* cnt) {
    const char* p = strstr(s, "Cnt:");
    if(!p) return false;
    p += 4;
    while(*p == ' ') p++;
    char* end = NULL;
    unsigned long v = strtoul(p, &end, 0); // base 0 = auto-detect 0x / decimal
    if(end == p) return false;
    *cnt = (uint32_t)v;
    return true;
}

bool rolljam_decode_describe(
    RawSignal* s,
    char* out,
    size_t out_sz,
    uint32_t* cnt,
    bool* has_cnt) {
    if(has_cnt) *has_cnt = false;
    if(cnt) *cnt = 0;
    if(out && out_sz) out[0] = '\0';
    if(!s || s->size < 16) return false;

    SubGhzEnvironment* env = subghz_environment_alloc();
    if(!env) return false;
    subghz_environment_set_protocol_registry(env, (void*)&subghz_protocol_registry);
    subghz_environment_set_came_atomo_rainbow_table_file_name(
        env, "/ext/subghz/assets/came_atomo");
    subghz_environment_set_alutech_at_4n_rainbow_table_file_name(
        env, "/ext/subghz/assets/alutech_at_4n");
    subghz_environment_set_nice_flor_s_rainbow_table_file_name(
        env, "/ext/subghz/assets/nice_flor_s");
    subghz_environment_load_keystore(env, "/ext/subghz/assets/keeloq_mfcodes");
    subghz_environment_load_keystore(env, "/ext/subghz/assets/keeloq_mfcodes_user");

    SubGhzReceiver* receiver = subghz_receiver_alloc_init(env);
    bool ok = false;
    if(receiver) {
        RjDecodeCtx ctx = {0};
        subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
        subghz_receiver_set_rx_callback(receiver, rj_decode_rx_cb, &ctx);
        subghz_receiver_reset(receiver);

        for(size_t i = 0; i < s->size && !ctx.base; i++) {
            int16_t v = s->data[i];
            uint32_t dur = (uint32_t)(v >= 0 ? v : -v);
            if(dur == 0) continue;
            subghz_receiver_decode(receiver, v >= 0, dur);
        }

        if(ctx.base && ctx.base->protocol && ctx.base->protocol->name) {
            const char* name = ctx.base->protocol->name;
            FuriString* str = furi_string_alloc();
            bool got = subghz_protocol_decoder_base_get_string(ctx.base, str);
            uint32_t c = 0;
            bool hc = got && rj_parse_cnt(furi_string_get_cstr(str), &c);
            if(out && out_sz) {
                if(hc)
                    snprintf(out, out_sz, "%s Cnt:%lu", name, (unsigned long)c);
                else
                    snprintf(out, out_sz, "%s", name);
            }
            if(hc) {
                if(cnt) *cnt = c;
                if(has_cnt) *has_cnt = true;
            }
            furi_string_free(str);
            ok = true;
        }
        subghz_receiver_free(receiver);
    }
    subghz_environment_free(env);
    return ok;
}

void rolljam_decode_slot(RollJamApp* app, uint8_t slot) {
    if(slot >= ROLLJAM_PWN_MAX) return;
    rolljam_decode_describe(
        &app->pwn_seq[slot],
        app->decode_info[slot],
        sizeof(app->decode_info[slot]),
        &app->decode_cnt[slot],
        &app->decode_has_cnt[slot]);
    if(app->decode_info[slot][0] == '\0')
        snprintf(app->decode_info[slot], sizeof(app->decode_info[slot]), "raw/undecoded");
}

void rolljam_decode_rolljam_pair(RollJamApp* app) {
    RawSignal* sig[2] = {&app->signal_first, &app->signal_second};
    for(uint8_t i = 0; i < 2; i++) {
        rolljam_decode_describe(
            sig[i],
            app->decode_info[i],
            sizeof(app->decode_info[i]),
            &app->decode_cnt[i],
            &app->decode_has_cnt[i]);
        if(app->decode_info[i][0] == '\0')
            snprintf(app->decode_info[i], sizeof(app->decode_info[i]), "raw/undecoded");
    }
}

void rolljam_decode_sequence_summary(RollJamApp* app, char* out, size_t out_sz) {
    if(!out || !out_sz) return;
    uint8_t n = app->pwn_captured;
    if(n == 0) {
        snprintf(out, out_sz, "no codes");
        return;
    }
    if(n > ROLLJAM_PWN_MAX) n = ROLLJAM_PWN_MAX;

    bool all_cnt = true;
    for(uint8_t i = 0; i < n; i++)
        if(!app->decode_has_cnt[i]) all_cnt = false;

    if(!all_cnt) {
        snprintf(out, out_sz, "cnt n/a (replay ok)");
        return;
    }

    bool seq = true, dup = false;
    for(uint8_t i = 1; i < n; i++) {
        uint32_t a = app->decode_cnt[i - 1];
        uint32_t b = app->decode_cnt[i];
        if(b == a) dup = true;
        if(b != a + 1) seq = false;
    }
    unsigned long first = (unsigned long)app->decode_cnt[0];
    unsigned long last = (unsigned long)app->decode_cnt[n - 1];
    if(dup)
        snprintf(out, out_sz, "cnt %lu..%lu DUP!", first, last);
    else if(seq)
        snprintf(out, out_sz, "cnt %lu>%lu seq OK", first, last);
    else
        snprintf(out, out_sz, "cnt %lu..%lu GAP", first, last);
}
