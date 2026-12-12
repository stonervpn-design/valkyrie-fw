#pragma once

#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/scene_manager.h>
#include <gui/modules/submenu.h>
#include <gui/modules/widget.h>
#include <gui/modules/text_box.h>
#include <gui/modules/byte_input.h>
#include <gui/modules/loading.h>
#include <storage/storage.h>

#include "bce_gate.h"
#include "engine/bce_engine.h"
#include "profiles/bce_profiles.h"

/* ViewDispatcher view IDs */
typedef enum {
    BceViewSubmenu,
    BceViewWidget,
    BceViewTextBox,
    BceViewByteInput,
    BceViewLoading,
} BceViewId;

/* Scene IDs — grown as scenes are added. */
typedef enum {
    BceSceneGate,
    BceSceneScan,
    BceSceneDevice,
    BceSceneServices,
    BceSceneChars,
    BceSceneChar,
    BceSceneCapture,
    BceSceneVuln,
    BceSceneCount,
} BceSceneId;

/* Custom events. Engine events are offset so they never clash with the
 * index-based submenu selection events (which start at 0). */
#define BCE_ENGINE_EVENT_BASE 0x1000UL
#define BCE_ENGINE_EVENT(e)   (BCE_ENGINE_EVENT_BASE + (uint32_t)(e))

typedef struct BleCentralApp {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;

    Submenu* submenu;
    Widget* widget;
    TextBox* text_box;
    FuriString* text_box_store;
    ByteInput* byte_input;
    Loading* loading;

    Storage* storage;
    BceEngine* engine;

    /* selection state carried between scenes */
    uint8_t sel_addr[6];
    uint8_t sel_addr_type;
    const char* sel_profile_name;
    BceProfileClass sel_profile_class;
    size_t sel_service_index;
    uint16_t sel_value_handle;
    uint8_t sel_props;
    uint8_t write_buf[BCE_CHAR_VALUE_MAX];
    uint8_t write_len;
    bool subscribed;
    uint8_t char_subview; /* 0=menu 1=text 2=byte-input */
    uint8_t char_pending; /* 0=none 1=read 2=write 3=fuzz 4=notif-view */
    uint8_t vuln_subview; /* vuln scene: 0=loading 1=hub 2=report 3=confirm */
} BleCentralApp;

extern const SceneManagerHandlers ble_central_scene_handlers;

BleCentralApp* ble_central_app_alloc(void);
void ble_central_app_free(BleCentralApp* app);
