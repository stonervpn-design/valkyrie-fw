#pragma once

#ifdef VALKYRIE_TPMS_HAS_GENERIC_GLOBAL

#include <lib/subghz/blocks/generic.h>

#define VALKYRIE_TPMS_ENDLESS_TX (subghz_block_generic_global.endless_tx)

#else

#define VALKYRIE_TPMS_ENDLESS_TX (false)

#endif
