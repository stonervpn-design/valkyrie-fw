#include "../ble_central_app_i.h"
#include <stdio.h>
#include <string.h>

#define CH_READ 1
#define CH_WRITE 2
#define CH_SUB 3
#define CH_FUZZ 4
#define CH_NOTIF 5

#define SUB_MENU 0
#define SUB_TEXT 1
#define SUB_INPUT 2

static BceCharacteristic* current_char(BleCentralApp* app) {
    const BceDevice* d = bce_engine_device(app->engine);
    BceService* s = d ? bce_device_service_at(d, app->sel_service_index) : NULL;
    if(!s) return NULL;
    for(size_t i = 0; i < bce_service_char_count(s); i++) {
        BceCharacteristic* c = bce_service_char_at(s, i);
        if(bce_char_value_handle(c) == app->sel_value_handle) return c;
    }
    return NULL;
}

static void show_value(BleCentralApp* app) {
    BceCharacteristic* c = current_char(app);
    furi_string_reset(app->text_box_store);
    furi_string_cat_printf(app->text_box_store, "handle %04X\n", app->sel_value_handle);
    if(c) {
        uint8_t len = 0;
        const uint8_t* v = bce_char_value(c, &len);
        furi_string_cat_printf(app->text_box_store, "value (%u):\n", len);
        for(uint8_t i = 0; i < len; i++) furi_string_cat_printf(app->text_box_store, "%02X ", v[i]);
        if(len == 0) furi_string_cat_str(app->text_box_store, "(empty)");
    }
    text_box_set_text(app->text_box, furi_string_get_cstr(app->text_box_store));
    text_box_set_focus(app->text_box, TextBoxFocusEnd);
    app->char_subview = SUB_TEXT;
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewTextBox);
}

static void show_notifications(BleCentralApp* app) {
    furi_string_reset(app->text_box_store);
    size_t n = bce_engine_notify_count(app->engine);
    furi_string_cat_printf(app->text_box_store, "notifications: %u\n", (unsigned)n);
    for(size_t i = 0; i < n; i++) {
        BceNotifyEntry e;
        if(!bce_engine_notify_at(app->engine, i, &e)) continue;
        furi_string_cat_printf(app->text_box_store, "%04X: ", e.handle);
        for(uint8_t b = 0; b < e.len; b++) furi_string_cat_printf(app->text_box_store, "%02X", e.data[b]);
        furi_string_cat_str(app->text_box_store, "\n");
    }
    text_box_set_text(app->text_box, furi_string_get_cstr(app->text_box_store));
    text_box_set_focus(app->text_box, TextBoxFocusEnd);
    app->char_subview = SUB_TEXT;
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewTextBox);
}

static void byte_input_done(void* context) {
    BleCentralApp* app = context;
    bool with_response = (app->sel_props & 0x08) != 0; /* else write-without-response */
    bce_engine_write(app->engine, app->sel_value_handle, app->write_buf, app->write_len, with_response);
    app->char_pending = 2;
    app->char_subview = SUB_MENU;
}

static void ch_item_cb(void* context, uint32_t index) {
    BleCentralApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void ch_build_menu(BleCentralApp* app, const char* status) {
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, status ? status : "Characteristic");
    uint8_t p = app->sel_props;
    if(p & 0x02) submenu_add_item(app->submenu, "Read", CH_READ, ch_item_cb, app);
    if(p & 0x0C) submenu_add_item(app->submenu, "Write hex", CH_WRITE, ch_item_cb, app);
    if(p & 0x30)
        submenu_add_item(
            app->submenu, app->subscribed ? "Unsubscribe" : "Subscribe", CH_SUB, ch_item_cb, app);
    if(p & 0x0C) submenu_add_item(app->submenu, "Fuzz (step write)", CH_FUZZ, ch_item_cb, app);
    if(app->subscribed)
        submenu_add_item(app->submenu, "View notifications", CH_NOTIF, ch_item_cb, app);
    app->char_subview = SUB_MENU;
}

void ble_central_scene_char_on_enter(void* context) {
    BleCentralApp* app = context;
    app->char_pending = 0;
    app->char_subview = SUB_MENU; /* don't trust prior scenes to have left it 0 */
    byte_input_set_result_callback(
        app->byte_input, byte_input_done, NULL, app, app->write_buf, 0);
    ch_build_menu(app, NULL);
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
}

bool ble_central_scene_char_on_event(void* context, SceneManagerEvent event) {
    BleCentralApp* app = context;

    if(event.type == SceneManagerEventTypeBack) {
        if(app->char_subview != SUB_MENU) {
            app->char_pending = 0;
            ch_build_menu(app, NULL);
            view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
            return true; /* back to action menu, not out of scene */
        }
        return false;
    }

    if(event.type == SceneManagerEventTypeTick) {
        if(app->char_subview == SUB_TEXT && app->char_pending == 4) show_notifications(app);
        return true;
    }

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event >= BCE_ENGINE_EVENT_BASE) {
            BceEngineEvent evt = (BceEngineEvent)(event.event - BCE_ENGINE_EVENT_BASE);
            if(evt == BceEvtOpDone) {
                if(app->char_pending == 1) {
                    show_value(app);
                } else if(app->char_pending == 2 || app->char_pending == 3) {
                    uint8_t st = bce_engine_last_status(app->engine);
                    ch_build_menu(app, st ? "Write: error" : "Write: ok");
                    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
                }
                app->char_pending = 0;
            }
            return true;
        }
        switch(event.event) {
        case CH_READ:
            app->char_pending = 1;
            bce_engine_read(app->engine, app->sel_value_handle);
            break;
        case CH_WRITE: {
            BceCharacteristic* c = current_char(app);
            uint8_t len = 0;
            if(c) bce_char_value(c, &len);
            if(len == 0) len = 1;
            if(len > 20) len = 20;
            app->write_len = len;
            byte_input_set_header_text(app->byte_input, "Write bytes, then save");
            byte_input_set_result_callback(
                app->byte_input, byte_input_done, NULL, app, app->write_buf, app->write_len);
            app->char_subview = SUB_INPUT;
            view_dispatcher_switch_to_view(app->view_dispatcher, BceViewByteInput);
            break;
        }
        case CH_SUB:
            if(!app->subscribed) {
                bce_engine_subscribe(app->engine, app->sel_value_handle);
                app->subscribed = true;
            } else {
                bce_engine_unsubscribe(app->engine, app->sel_value_handle);
                app->subscribed = false;
            }
            ch_build_menu(app, app->subscribed ? "Subscribed" : "Unsubscribed");
            break;
        case CH_FUZZ:
            app->write_buf[0]++;
            if(app->write_len == 0) app->write_len = 1;
            app->char_pending = 3;
            bce_engine_write(
                app->engine,
                app->sel_value_handle,
                app->write_buf,
                app->write_len,
                (app->sel_props & 0x08) != 0);
            break;
        case CH_NOTIF:
            app->char_pending = 4;
            show_notifications(app);
            break;
        default:
            break;
        }
        return true;
    }
    return false;
}

void ble_central_scene_char_on_exit(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
    app->char_subview = SUB_MENU;
    app->char_pending = 0;
}
