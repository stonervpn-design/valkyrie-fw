#include "custom_btn_i.h"
#include <string.h>

typedef struct {
    const char* proto;
    const char* up;
    const char* down;
    const char* left;
    const char* right;
} SubGhzBtnLabelEntry;

static const SubGhzBtnLabelEntry label_table[] = {

    { "KIA/HYU V0",   "Lock",  "Unlock", "Trunk",  "Panic"  },
    { "KIA/HYU V1",   "Lock",  "Unlock", "Trunk",  "Panic"  },
    { "KIA/HYU V2",   "Lock",  "Unlock", "Trunk",  "Panic"  },
    { "KIA/HYU V3/V4","Lock",  "Unlock", "Trunk",  "Panic"  },
    { "KIA/HYU V5",   "Lock",  "Unlock", "Trunk",  "Horn"   },
    { "KIA/HYU V6",   "Lock",  "Unlock", "Trunk",  "Panic"  },
    { "Kia V7",       "Lock",  "Unlock", "Trunk",  "Panic"  },

    { "VAG GROUP",    "Lock",  "Unlock", "Trunk",  NULL     }, // enc maps left+right both to Boot
    { "Porsche AG",   "Lock",  "Unlock", "Trunk",  "Panic"  },

    { "PSA GROUP",    "Lock",  "Unlock", "Trunk",  "Trunk"  },
    { "PSA OLD",      "Lock",  "Unlock", "Trunk",  "Trunk"  },

    { "FORD V0",      "Lock",  "Unlock", "Trunk",  NULL     },
    { "Ford V1",      "Unlock", "Panic",  "Lock",   "Trunk"  },
    { "Ford V2",      "Unlock", "Trunk",  "Panic",  "Start"  },

    { "MARELLI",      "Lock",  "Unlock", "Trunk",  NULL     },
    { "FIAT SPA",     "Lock",  "Unlock", "Trunk",  "Panic"  },
    { "Fiat V1",      "Lock",  "Unlock", "Trunk",  "Panic"  },

    { "Chrysler",     "Lock",  "Unlock", NULL,     NULL     },

    { "SUBARU",       "Lock",  "Unlock", "Trunk",  "Panic"  },
    { "SUZUKI",       "Panic", "Trunk",  "Lock",   "Unlock" },
    { "Mazda V0",     "Lock",  "Unlock", "Trunk",  "Panic"  },
    { "MazdaSiemens", "Lock",  "Unlock", "Trunk",  NULL     }, // enc set_max(3): no 4th button
    { "Mitsubishi V0","Lock",  "Unlock", NULL,     NULL     },
    { "Mitsubishi V0-a","Lock","Unlock", "Trunk",  "Horn"   }, // decoder names btn 4 = Horn
    { "Mitsubishi V3","Lock",  "Unlock", NULL,     NULL     }, // 2-button CRC fob; enc set_max(2)

    { "Audi",         "Lock",   "Unlock", "Trunk",  NULL     },
    { "Audi V1",      "Unlock", "Lock",   NULL,     NULL     },
    { "Hundai",       "Lock",   "Unlock", "Trunk",  NULL     },
    { "Mercedes",     "Lock",   "Unlock", "Trunk",  "Aux"    },
    { "Mazda Infinity","Lock",  "Unlock", "Trunk",  NULL     },
    { "HondaV2&V3",   "Unlock", "Lock",   "Trunk",  NULL     },
    { "Honda Static", "Lock",   "Unlock", "Trunk",  "Panic"  }, // page 2: see page2_table
    { "Renault V0",   "Lock",   "Unlock", NULL,     NULL     },
    { "Isuzu Static", "Lock",   "Unlock", NULL,     NULL     },
    { "Fiat V2",      "Unlock", "Lock",   "Trunk",  NULL     },
    { "Land Rover V0","Lock",   NULL,     NULL,     NULL     },
    { "VW-1",         "Unlock", "Lock",   NULL,     NULL     },
    { "Opel Rolling", "Unlock", "Lock",   NULL,     NULL     },
    { "Subaru V1",    "Lock",   "Unlock", "Trunk",  "Panic"  },
    { "BelKorn",      "Btn1",   "Btn2",   "Btn3",   "Btn4"   },
    // 2026-12-15 KAT 2nd-wave multi-button ports (up/down/left/right)
    { "Land Rover V2","Lock",   "Unlock", "Trunk",  NULL     },
    { "HCS361",       "Btn1",   "Btn2",   "Btn3",   "Btn4"   },
    { "HCS362",       "Btn1",   "Btn2",   "Btn3",   "Btn4"   },
    { "PPA",          "Btn1",   "Btn2",   "Btn3",   "Btn4"   },

    { "Scher-Khan",   "Lock",  "Unlock", "Trunk",  "Start"  },
    { "Star Line",    "Lock",  "Unlock", "Trunk",  "Start"  },
    { "Sheriff CFM",  "Lock",  "Unlock", "Trunk",  "Panic"  },

    { "Hitag-2",      "Lock",  "Unlock", NULL,     NULL     },

    // 2026-12-15 D-pad custom-button TX wired into rolling encoders
    { "SantaFe 13-16","Lock",  "Unlock", "Trunk",  "Panic"  },

    { NULL, NULL, NULL, NULL, NULL }
};

/* Page-2 labels, only for the few protocols that expose a 2nd page of custom
 * buttons. A NULL direction here = inactive (replay) on page 2. Kept as a
 * separate small table so the main table stays single-page (no per-row bloat). */
static const SubGhzBtnLabelEntry page2_table[] = {
    { "Honda Static", "Remote Start", "Lock x2", NULL, NULL },
    { NULL, NULL, NULL, NULL, NULL }
};

const char* subghz_custom_btn_get_label_for_proto(
    const char* proto_name, uint8_t btn_dir) {

    if(!proto_name || btn_dir == 0 || btn_dir > 4) return NULL;

    if(subghz_custom_btn_get_page() > 0) {
        for(const SubGhzBtnLabelEntry* e = page2_table; e->proto; e++) {
            if(strcmp(e->proto, proto_name) == 0) {
                switch(btn_dir) {
                case 1: return e->up;
                case 2: return e->down;
                case 3: return e->left;
                case 4: return e->right;
                }
            }
        }
        /* proto not page-2-aware: fall through to its page-1 labels (legacy
         * behaviour for star_line / scher_khan). */
    }

    for(const SubGhzBtnLabelEntry* e = label_table; e->proto; e++) {
        if(strcmp(e->proto, proto_name) == 0) {
            switch(btn_dir) {
            case 1: return e->up;
            case 2: return e->down;
            case 3: return e->left;
            case 4: return e->right;
            }
        }
    }
    return NULL;
}
