#include "bce_profile_menus.h"
#include <stddef.h>

const char* bce_profile_class_action_label(BceProfileClass klass) {
    switch(klass) {
    case BceClassSigService:
        return "Read standard info";
    case BceClassNordicUart:
        return "Open UART service";
    case BceClassFindMyTracker:
        return "Inspect tracker";
    case BceClassCommandEndpoint:
        return "Probe command chars";
    case BceClassGeneric:
    default:
        return NULL;
    }
}
