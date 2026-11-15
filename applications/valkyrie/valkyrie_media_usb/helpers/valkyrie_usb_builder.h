#pragma once

#include <furi.h>
#include <storage/storage.h>
#include "valkyrie_vfat.h"

typedef void (*ValkyrieUsbBuildProgress)(void* ctx, uint32_t done, uint32_t total, const char* name);

typedef enum {
    ValkyrieUsbBuildResultBuilt,
    ValkyrieUsbBuildResultError,
} ValkyrieUsbBuildResult;

typedef struct {
    Storage* storage;
    const char* source_dir;
    const char* meta_path;
    const char* label;
    bool recursive;
    const char* const* ensure_dirs;
    size_t ensure_dir_count;
} ValkyrieUsbBuildConfig;

ValkyrieUsbBuildResult valkyrie_usb_builder_run(
    const ValkyrieUsbBuildConfig* cfg,
    ValkyrieVfat** out_vfat,
    ValkyrieUsbBuildProgress cb,
    void* cb_ctx);
