#ifndef VALKYRIE_VFAT_PLAT_H
#define VALKYRIE_VFAT_PLAT_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct ValkyrieVfatFile ValkyrieVfatFile;

ValkyrieVfatFile* fvp_open_read(void* storage, const char* path);
ValkyrieVfatFile* fvp_open_rw(void* storage, const char* path);
uint32_t fvp_read(ValkyrieVfatFile* f, void* buf, uint32_t len);
uint32_t fvp_write(ValkyrieVfatFile* f, const void* buf, uint32_t len);
bool fvp_seek(ValkyrieVfatFile* f, uint64_t off);
uint64_t fvp_size(ValkyrieVfatFile* f);
void fvp_close(ValkyrieVfatFile* f);

#endif
