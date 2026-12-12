#include "../ble_central_app_i.h"
#include "engine/bce_vulnscan.h"
#include "engine/bce_gattdict.h"
#include "engine/bce_cve.h"
#include <furi_hal_rtc.h>
#include <stdio.h>
#include <string.h>

#define BCE_VULN_DIR EXT_PATH("apps_data/ble_central")

#define VULN_VIEW     1
#define VULN_PROBE    2
#define VULN_PROBE_GO 3

/* sub-view (app->vuln_subview) */
#define ST_LOADING 0
#define ST_HUB     1
#define ST_REPORT  2
#define ST_CONFIRM 3

#define VULN_MAX 32

static const char* sev_word(BceVulnSeverity s) {
    switch(s) {
    case BceVulnHigh: return "HIGH";
    case BceVulnMed: return "MED";
    case BceVulnLow: return "LOW";
    default: return "INFO";
    }
}

/* Appends "  uuid <full> [RwWNI]" for the characteristic owning `handle`. */
static void vuln_fmt_char(const BceDevice* d, uint16_t handle, FuriString* out) {
    if(!d || !handle) return;
    for(size_t si = 0; si < bce_device_service_count(d); si++) {
        BceService* s = bce_device_service_at(d, si);
        for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
            BceCharacteristic* c = bce_service_char_at(s, ci);
            if(bce_char_value_handle(c) != handle) continue;
            uint8_t ul = 0;
            const uint8_t* u = bce_char_uuid(c, &ul);
            if(ul == 2)
                furi_string_cat_printf(out, "  uuid 0x%02X%02X", u[1], u[0]);
            else if(ul == 16)
                furi_string_cat_printf(
                    out, "  uuid %02X%02X..%02X%02X", u[15], u[14], u[1], u[0]);
            else
                furi_string_cat_printf(out, "  uuid ?");
            uint8_t p = bce_char_props(c);
            furi_string_cat_printf(
                out, " [%s%s%s%s%s]\n",
                (p & 0x02) ? "R" : "", (p & 0x04) ? "w" : "", (p & 0x08) ? "W" : "",
                (p & 0x10) ? "N" : "", (p & 0x20) ? "I" : "");
            return;
        }
    }
}

/* Pulls the DIS string char whose 16-bit UUID is `want` into out (empty if
 * absent). */
static void vuln_dis_string(const BceDevice* d, uint16_t want, char* out, size_t out_size) {
    out[0] = '\0';
    for(size_t si = 0; si < bce_device_service_count(d); si++) {
        BceService* s = bce_device_service_at(d, si);
        for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
            BceCharacteristic* c = bce_service_char_at(s, ci);
            uint8_t cl = 0;
            const uint8_t* cu = bce_char_uuid(c, &cl);
            if(cl != 2 || (uint16_t)(cu[0] | (cu[1] << 8)) != want) continue;
            uint8_t vlen = 0;
            const uint8_t* v = bce_char_value(c, &vlen);
            size_t j = 0;
            for(uint8_t i = 0; i < vlen && j < out_size - 1; i++) {
                char ch = (char)v[i];
                out[j++] = (ch >= 0x20 && ch < 0x7F) ? ch : '.';
            }
            out[j] = '\0';
            return;
        }
    }
}

/* Appends the offline known-issue / RCE check: matches the peer's identity and
 * structure against the curated advisory table. */
static void vuln_append_cve(const BceDevice* d, FuriString* out) {
    if(!d) return;
    char mfr[40], model[40], fw[40];
    vuln_dis_string(d, 0x2A29, mfr, sizeof(mfr));
    vuln_dis_string(d, 0x2A24, model, sizeof(model));
    vuln_dis_string(d, 0x2A26, fw, sizeof(fw));

    bool has_dfu = false, dfu_writable = false;
    for(size_t si = 0; si < bce_device_service_count(d); si++) {
        BceService* s = bce_device_service_at(d, si);
        uint8_t ul = 0;
        const uint8_t* u = bce_service_uuid(s, &ul);
        if(ul == 2 && (uint16_t)(u[0] | (u[1] << 8)) == 0xFE59) {
            has_dfu = true;
            for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
                uint8_t p = bce_char_props(bce_service_char_at(s, ci));
                if(p & 0x0C) dfu_writable = true; /* write or write-no-rsp */
            }
        }
    }

    BceCveMatch m[8];
    size_t n = bce_cve_match(
        mfr[0] ? mfr : NULL, model[0] ? model : NULL, fw[0] ? fw : NULL, has_dfu, dfu_writable, m,
        8);

    furi_string_cat_str(out, "\n===== KNOWN-ISSUE / RCE CHECK =====\n");
    furi_string_cat_str(out, "(offline DB; a match is a lead to VERIFY)\n");
    if(n == 0) {
        furi_string_cat_str(out, "No advisory match for this identity.\n");
        return;
    }
    for(size_t i = 0; i < n; i++) {
        furi_string_cat_printf(out, "[HIGH] %s\n  %s\n", m[i].id, m[i].desc);
    }
}

/* Appends the full annotated device inventory: every service and characteristic
 * with its SIG name, meaning, decoded value and raw bytes. */
static void vuln_append_inventory(const BceDevice* d, FuriString* out) {
    if(!d) return;
    furi_string_cat_str(out, "===== DEVICE INVENTORY =====\n");
    for(size_t si = 0; si < bce_device_service_count(d); si++) {
        BceService* s = bce_device_service_at(d, si);
        uint8_t ul = 0;
        const uint8_t* u = bce_service_uuid(s, &ul);
        const char* sname = bce_gatt_service_name(u, ul);
        if(sname)
            furi_string_cat_printf(out, "\n# %s\n", sname);
        else if(ul == 2)
            furi_string_cat_printf(out, "\n# Service 0x%02X%02X\n", u[1], u[0]);
        else
            furi_string_cat_printf(out, "\n# Vendor service (128-bit)\n");
        const char* smean = bce_gatt_service_meaning(u, ul);
        if(smean) furi_string_cat_printf(out, "  %s\n", smean);

        for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
            BceCharacteristic* c = bce_service_char_at(s, ci);
            uint8_t cl = 0;
            const uint8_t* cu = bce_char_uuid(c, &cl);
            const char* cname = bce_gatt_char_name(cu, cl);
            uint8_t p = bce_char_props(c);
            if(cname)
                furi_string_cat_printf(out, " - %s", cname);
            else if(cl == 2)
                furi_string_cat_printf(out, " - Char 0x%02X%02X", cu[1], cu[0]);
            else
                furi_string_cat_printf(out, " - Vendor char");
            furi_string_cat_printf(
                out, " [%s%s%s%s%s]\n",
                (p & 0x02) ? "R" : "", (p & 0x04) ? "w" : "", (p & 0x08) ? "W" : "",
                (p & 0x10) ? "N" : "", (p & 0x20) ? "I" : "");

            const char* cmean = bce_gatt_char_meaning(cu, cl);
            if(cmean) furi_string_cat_printf(out, "     %s\n", cmean);

            uint8_t vlen = 0;
            const uint8_t* v = bce_char_value(c, &vlen);
            char dec[48];
            if(bce_gatt_decode_value(cu, cl, v, vlen, dec, sizeof(dec)))
                furi_string_cat_printf(out, "     = %s\n", dec);
            if(vlen > 0) {
                furi_string_cat_str(out, "     raw:");
                for(uint8_t b = 0; b < vlen && b < 24; b++)
                    furi_string_cat_printf(out, " %02X", v[b]);
                furi_string_cat_str(out, "\n");
            }
        }
    }
}

/* Runs the analyzer over the current tree, formats a ranked, annotated report
 * into text_box_store, and returns the finding count.
 * Runs on the GUI thread. Safe to read the tree lock-free because it is only
 * called from a ...Done custom event, by which point the worker has returned to
 * its queue and no connect/enumerate path is reachable from this scene. */
static size_t vuln_render(BleCentralApp* app, bool include_confirmed) {
    const BceDevice* d = bce_engine_device(app->engine);
    BceLinkFacts lf = {
        .addr_type = app->sel_addr_type,
        .has_name = app->sel_profile_name != NULL,
        .has_appearance = false,
    };
    BceVulnFinding* f = malloc(sizeof(BceVulnFinding) * VULN_MAX);
    size_t n = (d && f) ? bce_vulnscan_run(d, lf, f, VULN_MAX) : 0;
    size_t cc = include_confirmed ? bce_engine_vuln_confirmed_count(app->engine) : 0;

    /* severity tally (confirmed writes count as High) */
    unsigned hi = (unsigned)cc, md = 0, lo = 0, inf = 0;
    for(size_t i = 0; i < n; i++) {
        if(f[i].sev == BceVulnHigh) hi++;
        else if(f[i].sev == BceVulnMed) md++;
        else if(f[i].sev == BceVulnLow) lo++;
        else inf++;
    }

    furi_string_reset(app->text_box_store);
    const uint8_t* a = d ? bce_device_addr(d) : app->sel_addr;
    furi_string_cat_printf(
        app->text_box_store,
        "Vuln Hunt\n%02X:%02X:%02X:%02X:%02X:%02X\n%s\n%u findings  H:%u M:%u L:%u i:%u\n\n",
        a[0], a[1], a[2], a[3], a[4], a[5],
        app->sel_profile_name ? app->sel_profile_name : "(generic)",
        (unsigned)(n + cc), hi, md, lo, inf);

    for(size_t i = 0; i < cc; i++) {
        uint16_t h = 0;
        bce_engine_vuln_confirmed(app->engine, i, &h);
        furi_string_cat_printf(app->text_box_store, "HIGH  0x%04X\n  CONFIRMED auth-free write\n", h);
        vuln_fmt_char(d, h, app->text_box_store);
        furi_string_cat_str(
            app->text_box_store,
            "  why: a write of the char's own bytes was accepted with no pairing\n\n");
    }
    for(size_t i = 0; i < n; i++) {
        if(f[i].handle)
            furi_string_cat_printf(
                app->text_box_store, "%s  0x%04X\n  %s\n", sev_word(f[i].sev), f[i].handle, f[i].text);
        else
            furi_string_cat_printf(
                app->text_box_store, "%s\n  %s\n", sev_word(f[i].sev), f[i].text);
        vuln_fmt_char(d, f[i].handle, app->text_box_store);
        if(f[i].detail) furi_string_cat_printf(app->text_box_store, "  why: %s\n", f[i].detail);
        furi_string_cat_str(app->text_box_store, "\n");
    }

    vuln_append_cve(d, app->text_box_store);
    vuln_append_inventory(d, app->text_box_store);

    if(f) free(f);
    return n + cc;
}

static void vuln_save(BleCentralApp* app) {
    const BceDevice* d = bce_engine_device(app->engine);
    if(!d) return;
    storage_common_mkdir(app->storage, BCE_VULN_DIR);
    const uint8_t* a = bce_device_addr(d);
    uint32_t ts = furi_hal_rtc_get_timestamp();
    char path[128];
    snprintf(
        path, sizeof(path), "%s/%02X%02X%02X%02X%02X%02X-%lu.vuln.txt", BCE_VULN_DIR,
        a[0], a[1], a[2], a[3], a[4], a[5], (unsigned long)ts);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        const char* s = furi_string_get_cstr(app->text_box_store);
        storage_file_write(file, s, strlen(s));
        storage_file_close(file);
    }
    storage_file_free(file);
}

static void vuln_item_cb(void* context, uint32_t index) {
    BleCentralApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void vuln_build_hub(BleCentralApp* app, size_t count) {
    submenu_reset(app->submenu);
    char header[32];
    snprintf(header, sizeof(header), "Vuln: %u findings", (unsigned)count);
    submenu_set_header(app->submenu, header);
    submenu_add_item(app->submenu, "View findings", VULN_VIEW, vuln_item_cb, app);
    submenu_add_item(app->submenu, "Active probe (writes!)", VULN_PROBE, vuln_item_cb, app);
    app->vuln_subview = ST_HUB;
}

static void vuln_confirm_button_cb(GuiButtonType type, InputType input, void* context) {
    BleCentralApp* app = context;
    if(type == GuiButtonTypeCenter && input == InputTypeShort)
        view_dispatcher_send_custom_event(app->view_dispatcher, VULN_PROBE_GO);
}

static void vuln_show_confirm(BleCentralApp* app) {
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 4, AlignCenter, AlignTop, FontPrimary, "Active probe");
    widget_add_string_multiline_element(
        app->widget,
        64,
        20,
        AlignCenter,
        AlignTop,
        FontSecondary,
        "Writes each writable char\nback with its own bytes.\nMay trigger device actions.");
    widget_add_button_element(
        app->widget, GuiButtonTypeCenter, "Probe", vuln_confirm_button_cb, app);
    app->vuln_subview = ST_CONFIRM;
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewWidget);
}

void ble_central_scene_vuln_on_enter(void* context) {
    BleCentralApp* app = context;
    app->vuln_subview = ST_LOADING;
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewLoading);
    bce_engine_vuln_read_all(app->engine);
}

bool ble_central_scene_vuln_on_event(void* context, SceneManagerEvent event) {
    BleCentralApp* app = context;

    if(event.type == SceneManagerEventTypeBack) {
        if(app->vuln_subview == ST_REPORT || app->vuln_subview == ST_CONFIRM) {
            vuln_build_hub(app, scene_manager_get_scene_state(app->scene_manager, BceSceneVuln));
            view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
            return true;
        }
        return false; /* hub or loading -> pop to device */
    }

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event >= BCE_ENGINE_EVENT_BASE) {
            BceEngineEvent evt = (BceEngineEvent)(event.event - BCE_ENGINE_EVENT_BASE);
            if(evt == BceEvtVulnReadDone || evt == BceEvtVulnProbeDone) {
                size_t n = vuln_render(app, evt == BceEvtVulnProbeDone);
                vuln_save(app);
                scene_manager_set_scene_state(app->scene_manager, BceSceneVuln, n);
                if(evt == BceEvtVulnProbeDone) {
                    text_box_set_text(app->text_box, furi_string_get_cstr(app->text_box_store));
                    text_box_set_focus(app->text_box, TextBoxFocusStart);
                    app->vuln_subview = ST_REPORT;
                    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewTextBox);
                } else {
                    vuln_build_hub(app, n);
                    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
                }
            }
            return true;
        }
        if(event.event == VULN_VIEW) {
            text_box_set_text(app->text_box, furi_string_get_cstr(app->text_box_store));
            text_box_set_focus(app->text_box, TextBoxFocusStart);
            app->vuln_subview = ST_REPORT;
            view_dispatcher_switch_to_view(app->view_dispatcher, BceViewTextBox);
            return true;
        }
        if(event.event == VULN_PROBE) {
            vuln_show_confirm(app);
            return true;
        }
        if(event.event == VULN_PROBE_GO) {
            app->vuln_subview = ST_LOADING;
            view_dispatcher_switch_to_view(app->view_dispatcher, BceViewLoading);
            bce_engine_vuln_probe(app->engine);
            return true;
        }
        return true;
    }
    return false;
}

void ble_central_scene_vuln_on_exit(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
    widget_reset(app->widget);
    app->vuln_subview = ST_HUB;
}
