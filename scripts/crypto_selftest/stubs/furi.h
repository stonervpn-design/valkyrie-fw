#pragma once
/* Minimal host stub. The PSA crypto / brute-force translation units pull in
 * furi.h transitively (via bruteforce_types.h and ProtoPirate/defines.h) but
 * call nothing from it - they need only the integer types and bool. */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
