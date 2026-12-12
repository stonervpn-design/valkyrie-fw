#include "../ble_central_app_i.h"

#define BCE_SCENE_DECL(name)                                        \
    void ble_central_scene_##name##_on_enter(void* context);        \
    bool ble_central_scene_##name##_on_event(                       \
        void* context, SceneManagerEvent event);                    \
    void ble_central_scene_##name##_on_exit(void* context);

BCE_SCENE_DECL(gate)
BCE_SCENE_DECL(scan)
BCE_SCENE_DECL(device)
BCE_SCENE_DECL(services)
BCE_SCENE_DECL(chars)
BCE_SCENE_DECL(char)
BCE_SCENE_DECL(capture)
BCE_SCENE_DECL(vuln)

static const AppSceneOnEnterCallback bce_on_enter[BceSceneCount] = {
    [BceSceneGate] = ble_central_scene_gate_on_enter,
    [BceSceneScan] = ble_central_scene_scan_on_enter,
    [BceSceneDevice] = ble_central_scene_device_on_enter,
    [BceSceneServices] = ble_central_scene_services_on_enter,
    [BceSceneChars] = ble_central_scene_chars_on_enter,
    [BceSceneChar] = ble_central_scene_char_on_enter,
    [BceSceneCapture] = ble_central_scene_capture_on_enter,
    [BceSceneVuln] = ble_central_scene_vuln_on_enter,
};

static const AppSceneOnEventCallback bce_on_event[BceSceneCount] = {
    [BceSceneGate] = ble_central_scene_gate_on_event,
    [BceSceneScan] = ble_central_scene_scan_on_event,
    [BceSceneDevice] = ble_central_scene_device_on_event,
    [BceSceneServices] = ble_central_scene_services_on_event,
    [BceSceneChars] = ble_central_scene_chars_on_event,
    [BceSceneChar] = ble_central_scene_char_on_event,
    [BceSceneCapture] = ble_central_scene_capture_on_event,
    [BceSceneVuln] = ble_central_scene_vuln_on_event,
};

static const AppSceneOnExitCallback bce_on_exit[BceSceneCount] = {
    [BceSceneGate] = ble_central_scene_gate_on_exit,
    [BceSceneScan] = ble_central_scene_scan_on_exit,
    [BceSceneDevice] = ble_central_scene_device_on_exit,
    [BceSceneServices] = ble_central_scene_services_on_exit,
    [BceSceneChars] = ble_central_scene_chars_on_exit,
    [BceSceneChar] = ble_central_scene_char_on_exit,
    [BceSceneCapture] = ble_central_scene_capture_on_exit,
    [BceSceneVuln] = ble_central_scene_vuln_on_exit,
};

const SceneManagerHandlers ble_central_scene_handlers = {
    .on_enter_handlers = bce_on_enter,
    .on_event_handlers = bce_on_event,
    .on_exit_handlers = bce_on_exit,
    .scene_num = BceSceneCount,
};
