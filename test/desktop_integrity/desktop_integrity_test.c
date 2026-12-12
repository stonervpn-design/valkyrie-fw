/* Host unit test for desktop_integrity_should_reset().
 *
 * Build:
 *   gcc -I ../../applications/services/desktop/helpers \
 *       -o /tmp/dit desktop_integrity_test.c && /tmp/dit
 */
#include <stdio.h>
#include <stdbool.h>
#include "desktop_integrity.h"

static int fails = 0;
static void check(const char* name, bool got, bool want) {
    if(got != want) {
        printf("FAIL: %s got=%d want=%d\n", name, got, want);
        fails++;
    } else {
        printf("ok:   %s = %d\n", name, got);
    }
}

int main(void) {
    /* int_ok, ext_ok, setup_flag, finalize_pending -> should_reset */

    /* Data present on either store: never reset, regardless of the rest. */
    check("int_present",          desktop_integrity_should_reset(true,  false, true,  false), false);
    check("ext_present",          desktop_integrity_should_reset(false, true,  true,  false), false);
    check("both_present",         desktop_integrity_should_reset(true,  true,  true,  false), false);

    /* Data gone, but setup never completed (no flag): no reset. */
    check("gone_no_flag",         desktop_integrity_should_reset(false, false, false, false), false);

    /* Data gone + setup completed + nothing pending: genuine loss -> reset. */
    check("gone_flag_no_pending", desktop_integrity_should_reset(false, false, true,  false), true);

    /* Data gone + setup completed + finalize pending: data is about to be
     * created this tick -> must NOT reset (this is the loop fix). */
    check("gone_flag_pending",    desktop_integrity_should_reset(false, false, true,  true),  false);

    /* Data gone + no flag + pending (fresh finalize before flag write): no reset. */
    check("gone_no_flag_pending", desktop_integrity_should_reset(false, false, false, true),  false);

    if(fails == 0) { printf("\nALL PASS\n"); return 0; }
    printf("\n%d FAILED\n", fails);
    return 1;
}
