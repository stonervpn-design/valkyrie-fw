#ifndef VALKYRIE_VFAT_H
#define VALKYRIE_VFAT_H

#include <stdint.h>
#include <stdbool.h>
#include "valkyrie_vfat_plat.h"

#define VALKYRIE_VFAT_SECTOR 512u

typedef struct ValkyrieVfat ValkyrieVfat;

ValkyrieVfat* valkyrie_vfat_alloc(void* storage, const char* meta_path);
void valkyrie_vfat_free(ValkyrieVfat* v);

bool valkyrie_vfat_build_begin(ValkyrieVfat* v, uint64_t volume_bytes, const char* label);

bool valkyrie_vfat_build_mkdir(ValkyrieVfat* v, const char* dir);

bool valkyrie_vfat_build_add(ValkyrieVfat* v, const char* rel_path, const char* src_path, uint32_t size);

bool valkyrie_vfat_build_end(ValkyrieVfat* v);

uint32_t valkyrie_vfat_total_sectors(ValkyrieVfat* v);

bool valkyrie_vfat_read(ValkyrieVfat* v, uint32_t lba, uint32_t count, uint8_t* out, uint32_t out_cap, uint32_t* out_len);

#endif
