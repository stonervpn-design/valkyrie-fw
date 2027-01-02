#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/nfc_device.h>
#include <stdio.h>

// MIFARE Classic crack + dump over the Chameleon Ultra.
// Flow (blocking, one popup): reader mode -> HF14A scan -> CHECK_KEYS_OF_SECTORS
// with a built-in common-key dictionary (the CU tries the keys itself and
// returns which ones work) -> AUTH+READ every block with a recovered key ->
// assemble an MfClassicData and save a standard Flipper .nfc under /ext/nfc.
// Darkside/nested (non-default keys) are a later enhancement.

#define CU_MFC_TAG "ChameleonMfc"

typedef enum {
    ChameleonMfcEventStart = 0x3500,
} ChameleonMfcEvent;

// Widely-deployed MIFARE Classic default keys (real defaults, not placeholders).
static const uint8_t cu_mfc_dict[][6] = {
    {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5},
    {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5},
    {0xD3, 0xF7, 0xD3, 0xF7, 0xD3, 0xF7},
    {0x4D, 0x3A, 0x99, 0xC3, 0x51, 0xDD},
    {0x1A, 0x98, 0x2C, 0x7E, 0x45, 0x9A},
    {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x01},
    {0xA1, 0xB1, 0xC1, 0xD1, 0xE1, 0xF1},
    {0x71, 0x4C, 0x5C, 0x88, 0x6E, 0x97},
    {0x58, 0x7E, 0xE5, 0xF9, 0x35, 0x0F},
    {0xA0, 0x47, 0x8C, 0xC3, 0x90, 0x91},
    {0x53, 0x3C, 0xB6, 0xC7, 0x23, 0xF6},
    {0x8F, 0xD0, 0xA4, 0xF2, 0x56, 0xE9},
    {0xFC, 0x00, 0x18, 0x78, 0xF7, 0xA2},
};
#define CU_MFC_DICT_N (sizeof(cu_mfc_dict) / 6)

static void cu_mfc_popup(NfcApp* nfc, const char* header, const char* text) {
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, header, 64, 20, AlignCenter, AlignCenter);
    popup_set_text(popup, text, 64, 38, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
}

static uint64_t cu_mfc_key_to_u64(const uint8_t* k) {
    uint64_t v = 0;
    for(size_t i = 0; i < 6; i++) v = (v << 8) | k[i];
    return v;
}

// Run the whole crack synchronously. Returns true if a dump was saved.
static bool cu_mfc_run(NfcApp* nfc, char* summary, size_t summary_cap) {
    uint16_t st = 0, rl = 0;

    // 1) reader mode. The CU boots/returns in tag-emulate mode; a MIFARE scan
    // returns nothing unless it is switched to reader mode first. Verify the
    // switch actually took (retry once -- the first switch right after
    // emulation can be dropped), then let the reader field power up before
    // scanning, or the scan races an un-powered front-end and the CU reports no
    // card even though one is present.
    uint8_t reader = 1;
    bool mode_ok = chameleon_ble_exchange(
                       nfc->chameleon, CU_CMD_CHANGE_DEVICE_MODE, &reader, 1, &st, NULL, 0, &rl,
                       2500) &&
                   st == CU_STATUS_SUCCESS;
    if(!mode_ok) {
        furi_delay_ms(100);
        chameleon_ble_exchange(
            nfc->chameleon, CU_CMD_CHANGE_DEVICE_MODE, &reader, 1, &st, NULL, 0, &rl, 2500);
    }
    furi_delay_ms(200);

    // 2) scan: uidlen|uid|atqa[2]|sak|atslen|ats
    uint8_t scan[32];
    bool scanned = chameleon_ble_exchange(
                       nfc->chameleon, CU_CMD_HF14A_SCAN, NULL, 0, &st, scan, sizeof(scan), &rl,
                       3000) &&
                   st == CU_STATUS_HF_TAG_OK && rl >= 4;
    if(!scanned) {
        snprintf(summary, summary_cap, "No card on CU");
        return false;
    }
    uint8_t uid_len = scan[0];
    if(uid_len == 0 || uid_len > 10 || (uint16_t)(1 + uid_len + 3) > rl) {
        snprintf(summary, summary_cap, "Bad scan reply");
        return false;
    }
    const uint8_t* uid = &scan[1];
    const uint8_t* atqa = &scan[1 + uid_len];
    uint8_t sak = scan[1 + uid_len + 2];

    MfClassicType type;
    if(sak == 0x09) {
        type = MfClassicTypeMini;
    } else if(sak == 0x18 || sak == 0x19) {
        type = MfClassicType4k;
    } else {
        type = MfClassicType1k;
    }
    uint8_t sectors = mf_classic_get_total_sectors_num(type);

    // 3) dictionary key check (all-zero mask = check A+B for every sector)
    uint8_t* req = malloc(10 + CU_MFC_DICT_N * 6);
    uint8_t* resp = malloc(512);
    if(!req || !resp) {
        free(req);
        free(resp);
        snprintf(summary, summary_cap, "Out of memory");
        return false;
    }
    memset(req, 0, 10);
    for(size_t i = 0; i < CU_MFC_DICT_N; i++) memcpy(req + 10 + i * 6, cu_mfc_dict[i], 6);
    bool checked = chameleon_ble_exchange(
                       nfc->chameleon, CU_CMD_MF1_CHECK_KEYS_OF_SECTORS, req, 10 + CU_MFC_DICT_N * 6,
                       &st, resp, 512, &rl, 25000) &&
                   st == CU_STATUS_SUCCESS && rl >= 10 + (uint16_t)sectors * 12;
    free(req);
    if(!checked) {
        free(resp);
        snprintf(summary, summary_cap, "Key check failed");
        return false;
    }
    const uint8_t* found = resp; // found[10]
    const uint8_t* keys = resp + 10; // keys[40][2][6]

    // 4) build dump
    MfClassicData* data = mf_classic_alloc();
    mf_classic_reset(data);
    data->type = type;
    Iso14443_3aData* base = (Iso14443_3aData*)mf_classic_get_base_data(data);
    memset(base->uid, 0, sizeof(base->uid));
    memcpy(base->uid, uid, uid_len);
    base->uid_len = uid_len;
    base->atqa[0] = atqa[0];
    base->atqa[1] = atqa[1];
    base->sak = sak;

    uint8_t cracked = 0, blocks_read = 0;
    for(uint8_t s = 0; s < sectors; s++) {
        uint8_t shift = 6 - (s % 4) * 2;
        bool a = (found[s / 4] >> shift) & 0x02;
        bool b = (found[s / 4] >> shift) & 0x01;
        const uint8_t* ka = keys + s * 12;
        const uint8_t* kb = keys + s * 12 + 6;
        if(a) mf_classic_set_key_found(data, s, MfClassicKeyTypeA, cu_mfc_key_to_u64(ka));
        if(b) mf_classic_set_key_found(data, s, MfClassicKeyTypeB, cu_mfc_key_to_u64(kb));
        if(!a && !b) continue;
        cracked++;

        uint8_t use_type = a ? 0x60 : 0x61; // 0x60=A, 0x61=B
        const uint8_t* use_key = a ? ka : kb;
        uint8_t first = mf_classic_get_first_block_num_of_sector(s);
        uint8_t nblocks = (s < 32) ? 4 : 16;
        for(uint8_t blk = first; blk < first + nblocks; blk++) {
            uint8_t rreq[8] = {use_type, blk, 0, 0, 0, 0, 0, 0};
            memcpy(&rreq[2], use_key, 6);
            uint8_t bdata[16];
            uint16_t brl = 0, bst = 0;
            bool okb = chameleon_ble_exchange(
                           nfc->chameleon, CU_CMD_MF1_READ_ONE_BLOCK, rreq, sizeof(rreq), &bst,
                           bdata, sizeof(bdata), &brl, 2500) &&
                       bst == CU_STATUS_HF_TAG_OK && brl >= 16;
            if(!okb) continue;
            MfClassicBlock mb;
            memcpy(mb.data, bdata, 16);
            mf_classic_set_block_read(data, blk, &mb);
            blocks_read++;
        }
    }

    // 5) save .nfc
    char path[96];
    char uidhex[21];
    size_t p = 0;
    for(uint8_t i = 0; i < uid_len && p + 2 < sizeof(uidhex); i++)
        p += (size_t)snprintf(uidhex + p, sizeof(uidhex) - p, "%02X", uid[i]);
    snprintf(path, sizeof(path), "%s/CU_MFC_%s.nfc", NFC_APP_FOLDER, uidhex);

    NfcDevice* dev = nfc_device_alloc();
    nfc_device_set_data(dev, NfcProtocolMfClassic, data);
    bool saved = nfc_device_save(dev, path);
    nfc_device_free(dev);
    mf_classic_free(data);
    free(resp);

    snprintf(
        summary,
        summary_cap,
        "Keys %u/%u  Blocks %u\n%s",
        cracked,
        sectors,
        blocks_read,
        saved ? uidhex : "SAVE FAILED");
    return saved;
}

void nfc_scene_chameleon_mfc_on_enter(void* context) {
    NfcApp* nfc = context;
    cu_mfc_popup(nfc, "MIFARE Classic", "Place card on CU...");
    view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonMfcEventStart);
}

bool nfc_scene_chameleon_mfc_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom && event.event == ChameleonMfcEventStart) {
        cu_mfc_popup(nfc, "MIFARE Classic", "Cracking...\nkeep card still");
        char summary[64];
        bool ok = cu_mfc_run(nfc, summary, sizeof(summary));
        cu_mfc_popup(nfc, ok ? "Saved to /ext/nfc" : "Done", summary);
        consumed = true;
    }
    return consumed;
}

void nfc_scene_chameleon_mfc_on_exit(void* context) {
    NfcApp* nfc = context;
    popup_reset(nfc->popup);
}
