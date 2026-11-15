#include "sub_preset.h"
#include <string.h>

// Return a pointer just past `key` where `key` appears at the start of a line, else NULL.
static const char* find_line_value(const char* s, const char* key) {
    size_t klen = strlen(key);
    const char* p = s;
    while(p && *p) {
        if(strncmp(p, key, klen) == 0) return p + klen;
        p = strchr(p, '\n');
        if(p) p++;
    }
    return NULL;
}

// Map a .sub Preset: value (full "FuriHalSubGhzPreset..." or short "AM650") to the FAP preset
// index, or -1 if unknown. Lets the FAP honor a standard captured modulation on replay.
static int valkyrie_std_preset_index(const char* name) {
    if (strstr(name, "Ook270") || strcmp(name, "AM270") == 0) return 0;
    if (strstr(name, "Ook650") || strcmp(name, "AM650") == 0) return 1;
    if (strstr(name, "2FSKDev238") || strcmp(name, "FM238") == 0) return 2;
    if (strstr(name, "2FSKDev476") || strcmp(name, "FM476") == 0) return 3;
    return -1;
}

static int hexval(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool valkyrie_sub_preset_parse(const char* sub_text, ValkyriePreset* out) {
    if(!out) return false;
    out->has_custom = false;
    out->name[0] = '\0';
    out->std_idx = -1;
    out->regs_len = 0;
    if(!sub_text) return false;

    // Capture the Preset: value (optional, informational).
    const char* pv = find_line_value(sub_text, "Preset:");
    if(pv) {
        while(*pv == ' ' || *pv == '\t') pv++;
        size_t i = 0;
        while(pv[i] && pv[i] != '\r' && pv[i] != '\n' && i < VALKYRIE_PRESET_NAME_MAX - 1) {
            out->name[i] = pv[i];
            i++;
        }
        out->name[i] = '\0';
    }
    out->std_idx = valkyrie_std_preset_index(out->name);

    // Custom regs: present only when the .sub carries a Custom_preset_data line.
    const char* d = find_line_value(sub_text, "Custom_preset_data:");
    if(!d) return false;

    size_t n = 0;
    const char* p = d;
    while(*p && *p != '\r' && *p != '\n') {
        while(*p == ' ' || *p == '\t') p++;
        if(!*p || *p == '\r' || *p == '\n') break;
        int hi = hexval(p[0]);
        int lo = hexval(p[1]);
        if(hi < 0 || lo < 0) { // non-hex or a lone nibble -> malformed, fall back
            out->regs_len = 0;
            return false;
        }
        if(n >= VALKYRIE_PRESET_REGS_MAX) { // too large -> fall back
            out->regs_len = 0;
            return false;
        }
        out->regs[n++] = (uint8_t)((hi << 4) | lo);
        p += 2;
    }
    if(n == 0) return false;
    out->regs_len = n;
    out->has_custom = true;
    return true;
}
