#pragma once

#include "app.h"

void valkyrieportal_render_menu(App* app);
void valkyrieportal_menu_select(App* app, uint32_t index);

void valkyrieportal_ssid_submitted(App* app);

void valkyrieportal_sync_saved_results(App* app, bool background);
void valkyrieportal_show_saved_results(App* app);

View* valkyrieportal_qr_view_alloc(App* app);
