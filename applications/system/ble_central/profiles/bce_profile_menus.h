#pragma once

#include "bce_profiles.h"

/* Class-appropriate action label shown on the connected-device menu for a
 * recognized peer. The action itself enters the GATT explorer, highlighting
 * what the class typically exposes. */
const char* bce_profile_class_action_label(BceProfileClass klass);
