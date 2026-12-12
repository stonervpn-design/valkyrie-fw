#include "bce_gate.h"
#include <stdio.h>

static int failures = 0;
#define CHECK(cond, msg)                                           \
    do {                                                           \
        if(!(cond)) {                                              \
            printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
            failures++;                                            \
        }                                                          \
    } while(0)

int main(void) {
    CHECK(bce_gate_should_block(false) == true, "Light stack blocks");
    CHECK(bce_gate_should_block(true) == false, "Full stack proceeds");
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
