#include "../subghz_i.h"
#include "subghz/types.h"
#include "../helpers/subghz_custom_event.h"
#include <lib/subghz/protocols/raw.h>
#include <gui/modules/validators.h>
#include <toolbox/name_generator.h>
#include <storage/storage.h>

static void subghz_scene_save_name_apply_prefix(SubGhz* subghz, char* name_buf, size_t max_len) {
    if(subghz->last_settings->file_prefix[0] == '\0') return;

    char tmp[SUBGHZ_MAX_LEN_NAME + sizeof(subghz->last_settings->file_prefix)];
    snprintf(tmp, sizeof(tmp), "%s%s", subghz->last_settings->file_prefix, name_buf);
    strncpy(name_buf, tmp, max_len - 1);
    name_buf[max_len - 1] = '\0';
}

/* Auto-organise captures: derive a filesystem-safe sub-folder from the decoder /
 * car-brand protocol name (e.g. "KIA/HYU V0" -> "KIA_HYU V0"), create it under
 * /ext/subghz, and point file_path at it. Flat folder if proto is empty. */
static void subghz_scene_save_name_set_proto_folder(const char* proto, FuriString* out_dir) {
    if(proto == NULL || proto[0] == '\0') {
        furi_string_set(out_dir, SUBGHZ_APP_FOLDER);
        return;
    }
    char folder[SUBGHZ_MAX_LEN_NAME] = {0};
    size_t j = 0;
    for(size_t i = 0; proto[i] != '\0' && j < sizeof(folder) - 1U; i++) {
        char c = proto[i];
        if(c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
           c == '>' || c == '|') {
            c = '_';
        }
        folder[j++] = c;
    }
    folder[j] = '\0';
    furi_string_printf(out_dir, "%s/%s", SUBGHZ_APP_FOLDER, folder);
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, furi_string_get_cstr(out_dir));
    furi_record_close(RECORD_STORAGE);
}

void subghz_scene_save_name_text_input_callback(void* context) {
    furi_assert(context);
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventSceneSaveName);
}

void subghz_scene_save_name_on_enter(void* context) {
    SubGhz* subghz = context;

    TextInput* text_input = subghz->text_input;
    bool dev_name_empty = false;

    FuriString* file_name = furi_string_alloc();
    FuriString* dir_name = furi_string_alloc();

    char file_name_buf[SUBGHZ_MAX_LEN_NAME] = {0};
    DateTime* datetime = subghz->save_datetime_set ? &subghz->save_datetime : NULL;
    subghz->save_datetime_set = false;
    if(!subghz_path_is_file(subghz->file_path)) {
        SubGhzProtocolDecoderBase* decoder_result = subghz_txrx_get_decoder(subghz->txrx);

        const char* proto_name = NULL;
        if(decoder_result != NULL && decoder_result->protocol != NULL &&
           strlen(decoder_result->protocol->name) != 0) {
            proto_name = decoder_result->protocol->name;
        }
        bool from_set_type =
            scene_manager_has_previous_scene(subghz->scene_manager, SubGhzSceneSetType);

        // Auto-organise: always stamp the date-time into the name, and (for a
        // decoded capture that isn't a manual Add) file it in a per-decoder/
        // car-brand sub-folder under /ext/subghz.
        name_generator_make_detailed_datetime(
            file_name_buf, SUBGHZ_MAX_LEN_NAME, proto_name, datetime);
        subghz_scene_save_name_apply_prefix(subghz, file_name_buf, SUBGHZ_MAX_LEN_NAME);

        if(proto_name != NULL && !from_set_type) {
            subghz_scene_save_name_set_proto_folder(proto_name, subghz->file_path);
        } else {
            furi_string_set(subghz->file_path, SUBGHZ_APP_FOLDER);
        }
        furi_string_set(file_name, file_name_buf);

        dev_name_empty = true;
    } else {
        furi_string_reset(subghz->file_path_tmp);
        furi_string_set(subghz->file_path_tmp, subghz->file_path);
        path_extract_dirname(furi_string_get_cstr(subghz->file_path), dir_name);
        path_extract_filename(subghz->file_path, file_name, true);
        if(scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneReadRAW) !=
           SubGhzCustomEventManagerNoSet) {
            if(scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneReadRAW) ==
               SubGhzCustomEventManagerSetRAW) {
                dev_name_empty = true;
                name_generator_make_auto_datetime(
                    file_name_buf, SUBGHZ_MAX_LEN_NAME, "RAW", datetime);
                subghz_scene_save_name_apply_prefix(subghz, file_name_buf, SUBGHZ_MAX_LEN_NAME);
                furi_string_set(file_name, file_name_buf);
            }
        }
        furi_string_set(subghz->file_path, dir_name);
    }

    strncpy(subghz->file_name_tmp, furi_string_get_cstr(file_name), SUBGHZ_MAX_LEN_NAME);
    text_input_set_header_text(text_input, "Name signal");
    text_input_set_result_callback(
        text_input,
        subghz_scene_save_name_text_input_callback,
        subghz,
        subghz->file_name_tmp,
        SUBGHZ_MAX_LEN_NAME,
        dev_name_empty);

    ValidatorIsFile* validator_is_file = validator_is_file_alloc_init(
        furi_string_get_cstr(subghz->file_path), SUBGHZ_APP_FILENAME_EXTENSION, "");
    text_input_set_validator(text_input, validator_is_file_callback, validator_is_file);

    furi_string_free(file_name);
    furi_string_free(dir_name);

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdTextInput);
}

bool subghz_scene_save_name_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    if(event.type == SceneManagerEventTypeBack) {

        furi_string_set(subghz->file_path, SUBGHZ_APP_FOLDER);

        if(!(strcmp(subghz->file_name_tmp, "") == 0) ||
           scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneReadRAW) !=
               SubGhzCustomEventManagerNoSet) {
            if(!scene_manager_has_previous_scene(subghz->scene_manager, SubGhzSceneDecodeRAW)) {
                furi_string_set(subghz->file_path, subghz->file_path_tmp);
            }
        }

        scene_manager_previous_scene(subghz->scene_manager);

        return true;
    } else if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubGhzCustomEventSceneSaveName) {
            if(strcmp(subghz->file_name_tmp, "") != 0) {
                furi_string_cat_printf(
                    subghz->file_path,
                    "/%s%s",
                    subghz->file_name_tmp,
                    SUBGHZ_APP_FILENAME_EXTENSION);
                if(subghz_path_is_file(subghz->file_path_tmp)) {
                    if(!subghz_rename_file(subghz)) {
                        return false;
                    }
                } else {
                    if(scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneSetType) !=
                       SubGhzCustomEventManagerNoSet) {
                        subghz_save_protocol_to_file(
                            subghz,
                            subghz_txrx_get_fff_data(subghz->txrx),
                            furi_string_get_cstr(subghz->file_path));
                        scene_manager_set_scene_state(
                            subghz->scene_manager,
                            SubGhzSceneSetType,
                            SubGhzCustomEventManagerNoSet);
                    } else {
                        const char* hist_proto = subghz_history_get_protocol_name(
                            subghz->history, subghz->idx_menu_chosen);
                        if(strcmp(hist_proto, "RAW") != 0 ||
                           !subghz_history_copy_item_to_file(
                               subghz->history,
                               subghz->idx_menu_chosen,
                               furi_string_get_cstr(subghz->file_path))) {
                            subghz_save_protocol_to_file(
                                subghz,
                                subghz_history_get_raw_data(
                                    subghz->history, subghz->idx_menu_chosen),
                                furi_string_get_cstr(subghz->file_path));
                        }
                        if(scene_manager_has_previous_scene(
                               subghz->scene_manager, SubGhzSceneDecodeRAW) &&
                           strcmp(hist_proto, "RAW") != 0 &&
                           !furi_string_empty(subghz->decode_raw_source)) {
                            subghz_loading_cover_show(subghz, "SAVING");
                            subghz_save_append_raw_from_file(
                                furi_string_get_cstr(subghz->file_path),
                                furi_string_get_cstr(subghz->decode_raw_source));
                            subghz_loading_cover_hide(subghz);
                        }
                    }
                }

                if(scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneReadRAW) !=
                   SubGhzCustomEventManagerNoSet) {
                    subghz_protocol_raw_gen_fff_data(
                        subghz_txrx_get_fff_data(subghz->txrx),
                        furi_string_get_cstr(subghz->file_path),
                        subghz_txrx_radio_device_get_name(subghz->txrx));
                    scene_manager_set_scene_state(
                        subghz->scene_manager, SubGhzSceneReadRAW, SubGhzCustomEventManagerNoSet);
                } else {
                    subghz_file_name_clear(subghz);
                }

                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSaveSuccess);
                return true;
            } else {
                furi_string_set(subghz->error_str, "No name file");
                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneShowErrorSub);
                return true;
            }
        }
    }
    return false;
}

void subghz_scene_save_name_on_exit(void* context) {
    SubGhz* subghz = context;

    void* validator_context = text_input_get_validator_callback_context(subghz->text_input);
    text_input_set_validator(subghz->text_input, NULL, NULL);
    validator_is_file_free(validator_context);

    text_input_reset(subghz->text_input);
}
