#pragma once

// Map a FAP op return code to the one-line token written to
// /ext/apps_data/valkyrie_companion/io_status.txt. The companion reads this after
// launching the FAP to learn the REAL result of the op (not just that it launched):
//   0  -> "ok"          op succeeded
//  -2  -> "radio-fail"  the radio op (RX capture / TX) failed
//  -3  -> "no-device"   no CC1101 could be started (internal/external)
//  else-> "bad-args"    unparseable/unknown launch args (-1 and anything else)
static inline const char* valkyrie_status_token(int rc) {
    switch(rc) {
    case 0:
        return "ok";
    case -2:
        return "radio-fail";
    case -3:
        return "no-device";
    default:
        return "bad-args";
    }
}
