#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define VALKYRIE_PRESET_NAME_MAX 48
#define VALKYRIE_PRESET_REGS_MAX 128

typedef struct {
    bool has_custom;                   // true => regs[0..regs_len) is a valid custom CC1101 preset
    char name[VALKYRIE_PRESET_NAME_MAX];    // the Preset: value from the .sub (may be empty)
    int std_idx;                       // standard preset index from the name (0=AM270 1=AM650 2=FM238 3=FM476), -1 if none/unknown
    uint8_t regs[VALKYRIE_PRESET_REGS_MAX]; // parsed Custom_preset_data bytes
    size_t regs_len;
} ValkyriePreset;

// Parse a Flipper .sub text for its embedded preset. Always fills *out.
// Returns out->has_custom:
//   true  -> a valid "Custom_preset_data:" byte block was parsed into regs[0..regs_len);
//            the FAP should load FuriHalSubGhzPresetCustom with these regs.
//   false -> no custom data present, or it was malformed -> the FAP falls back to the
//            CLI preset index (AM270/AM650/FM238/FM476). A malformed block never TXes.
bool valkyrie_sub_preset_parse(const char* sub_text, ValkyriePreset* out);
