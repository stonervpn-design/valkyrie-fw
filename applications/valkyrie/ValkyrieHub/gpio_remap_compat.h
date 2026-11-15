#pragma once

#if __has_include(<gpio_remap/gpio_remap_settings.h>)
#include <gpio_remap/gpio_remap_settings.h>
#else

#include <furi.h>
#include <saved_struct.h>
#include <storage/storage.h>

typedef enum {
    GpioRemapEsp32UartUsart = 0,
    GpioRemapEsp32UartLpuart = 1,
} GpioRemapEsp32Uart;

typedef struct {
    uint8_t esp32_uart_channel;
} GpioRemapSettings;

#define VALKYRIEHUB_GPIO_REMAP_FILE_NAME ".valkyriehub_gpio_remap.settings"
#define VALKYRIEHUB_GPIO_REMAP_PATH INT_PATH(VALKYRIEHUB_GPIO_REMAP_FILE_NAME)
#define VALKYRIEHUB_GPIO_REMAP_VER  (1)
#define VALKYRIEHUB_GPIO_REMAP_MAGIC (0x1A)

static inline void gpio_remap_settings_save(const GpioRemapSettings* settings) {
    furi_assert(settings);
    saved_struct_save(
        VALKYRIEHUB_GPIO_REMAP_PATH,
        settings,
        sizeof(GpioRemapSettings),
        VALKYRIEHUB_GPIO_REMAP_MAGIC,
        VALKYRIEHUB_GPIO_REMAP_VER);
}

static inline void gpio_remap_settings_load(GpioRemapSettings* settings) {
    furi_assert(settings);
    bool success = saved_struct_load(
        VALKYRIEHUB_GPIO_REMAP_PATH,
        settings,
        sizeof(GpioRemapSettings),
        VALKYRIEHUB_GPIO_REMAP_MAGIC,
        VALKYRIEHUB_GPIO_REMAP_VER);

    if(!success) {
        settings->esp32_uart_channel = GpioRemapEsp32UartUsart;
        gpio_remap_settings_save(settings);
    }
}

#endif
