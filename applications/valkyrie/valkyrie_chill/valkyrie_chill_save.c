#include "app.h"

#include <storage/storage.h>
#include <string.h>

#define VALKYRIE_CHILL_SAVE_DIR  "/ext/apps_data/valkyrie_chill"
#define VALKYRIE_CHILL_SAVE_PATH VALKYRIE_CHILL_SAVE_DIR "/.cache"
#define VALKYRIE_CHILL_SAVE_MAGIC 0x464C4331u
#define VALKYRIE_CHILL_XOR_SEED    0x9E3779B1u

static void xor_crypt(uint8_t* data, size_t len) {
    uint32_t s = VALKYRIE_CHILL_XOR_SEED;
    for(size_t i = 0; i < len; i++) {
        s = s * 1103515245u + 12345u;
        data[i] ^= (uint8_t)(s >> 16);
    }
}

void valkyrie_chill_save_load(App* app) {
    memset(&app->save, 0, sizeof(app->save));
    app->save.magic = VALKYRIE_CHILL_SAVE_MAGIC;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    if(storage_file_open(file, VALKYRIE_CHILL_SAVE_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        ValkyrieChillSaveData loaded;
        size_t got = storage_file_read(file, &loaded, sizeof(loaded));
        if(got == sizeof(loaded)) {
            xor_crypt((uint8_t*)&loaded, sizeof(loaded));
            if(loaded.magic == VALKYRIE_CHILL_SAVE_MAGIC) {
                app->save = loaded;
            }
        }
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

void valkyrie_chill_save_write(App* app) {
    app->save.magic = VALKYRIE_CHILL_SAVE_MAGIC;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, "/ext/apps_data");
    storage_simply_mkdir(storage, VALKYRIE_CHILL_SAVE_DIR);

    File* file = storage_file_alloc(storage);
    if(storage_file_open(file, VALKYRIE_CHILL_SAVE_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        ValkyrieChillSaveData out = app->save;
        xor_crypt((uint8_t*)&out, sizeof(out));
        storage_file_write(file, &out, sizeof(out));
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

void valkyrie_chill_save_note_read(App* app, ContentKind kind) {
    switch(kind) {
    case ContentKindJoke:
        app->save.jokes_read++;
        break;
    case ContentKindRiddle:
        app->save.riddles_read++;
        break;
    case ContentKindFact:
        app->save.facts_read++;
        break;
    case ContentKindStatistic:
        app->save.statistics_read++;
        break;
    case ContentKindYoMama:
        app->save.yo_mama_read++;
        break;
    }
    valkyrie_chill_save_write(app);
}

void valkyrie_chill_save_note_score(App* app, uint32_t score) {
    if(score > app->save.high_score) {
        app->save.high_score = score;
        valkyrie_chill_save_write(app);
    }
}

void valkyrie_chill_save_note_mindful(App* app) {
    app->save.mindful_sessions++;
    valkyrie_chill_save_write(app);
}

void valkyrie_chill_save_note_long_wait(App* app) {
    app->save.long_waits++;
    valkyrie_chill_save_write(app);
}
