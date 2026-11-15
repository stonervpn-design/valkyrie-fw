#ifndef VALKYRIE_VFAT_DISKIO_H
#define VALKYRIE_VFAT_DISKIO_H

#include <stdint.h>
#include "valkyrie_vfat.h"

void valkyrie_vfat_diskio_bind(ValkyrieVfat* v);
void valkyrie_vfat_diskio_unbind(void);
int valkyrie_vfat_diskio_ready(void);
uint32_t valkyrie_vfat_diskio_sector_count(void);
int valkyrie_vfat_diskio_read(uint32_t sector, uint8_t* buf, uint32_t count);
int valkyrie_vfat_diskio_write(uint32_t sector, const uint8_t* buf, uint32_t count);

#endif
