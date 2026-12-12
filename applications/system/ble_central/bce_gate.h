#pragma once

#include <stdbool.h>

/* The app requires the Full BLE radio stack (central role). Pure predicate so
 * the entry gate is unit-testable without the stack. */
static inline bool bce_gate_should_block(bool stack_ok) {
    return !stack_ok;
}
