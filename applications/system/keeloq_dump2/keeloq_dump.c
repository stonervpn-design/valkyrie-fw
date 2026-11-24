// KeeLoq Keystore Dump - export the on-device manufacturer keystore as plaintext.
//
// /ext/subghz/assets/keeloq_mfcodes is AES-256-CBC with its key in the STM32WB55
// secure enclave (slot 1). We never read the key: subghz_keystore_load() asks the
// enclave to decrypt the file into an in-memory array, exactly as the firmware
// does at boot. We then write that array out as KEY:TYPE:NAME so it can be merged
// with an existing keystore. Runs on real hardware only (no enclave in an emu).
//
// Output: /ext/keeloq_plain.txt

#include <furi.h>
#include <furi_hal.h>
#include <storage/storage.h>
#include <dialogs/dialogs.h>
#include <lib/subghz/subghz_keystore.h>

#define TAG "KeeLoqDump"

#define OUT_PATH "/ext/keeloq_plain.txt"

// Every keystore file we try to decrypt, in order. The last two let you drop an
// *extra* encrypted keystore (e.g. a newer firmware's keeloq_mfcodes) on the SD
// without touching the installed one - the enclave key is the same for all.
static const char* const KEELOQ_INPUTS[] = {
    "/ext/subghz/assets/keeloq_mfcodes",
    "/ext/subghz/assets/keeloq_mfcodes_user",
    "/ext/keeloq_extra_mfcodes",
    "/ext/keeloq_extra_mfcodes_user",
    // Batch slots: drop any firmware's encrypted keeloq_mfcodes here (same
    // enclave key decrypts all) to sweep several at once. Missing = skipped.
    "/ext/keeloq_src/0",
    "/ext/keeloq_src/1",
    "/ext/keeloq_src/2",
    "/ext/keeloq_src/3",
    "/ext/keeloq_src/4",
    "/ext/keeloq_src/5",
    "/ext/keeloq_src/6",
    "/ext/keeloq_src/7",
    "/ext/keeloq_src/8",
    "/ext/keeloq_src/9",
};

// Decrypt one keystore file and append its keys to the open output file.
// Returns the number of keys written (0 if the file is absent/unreadable).
static size_t keeloq_dump_file(const char* in_path, File* out) {
    SubGhzKeystore* ks = subghz_keystore_alloc();
    size_t count = 0;

    if(subghz_keystore_load(ks, in_path)) {
        SubGhzKeyArray_t* arr = subghz_keystore_get_data(ks);
        FuriString* line = furi_string_alloc();
        for
            M_EACH(k, *arr, SubGhzKeyArray_t) {
                furi_string_printf(
                    line,
                    "%08lX%08lX:%u:%s\n",
                    (unsigned long)(k->key >> 32),
                    (unsigned long)(k->key & 0xFFFFFFFFUL),
                    k->type,
                    furi_string_get_cstr(k->name));
                storage_file_write(out, furi_string_get_cstr(line), furi_string_size(line));
                count++;
            }
        furi_string_free(line);
    } else {
        FURI_LOG_W(TAG, "skip (not found/unreadable): %s", in_path);
    }

    subghz_keystore_free(ks);
    return count;
}

int32_t keeloq_dump_app(void* p) {
    UNUSED(p);
    Storage* storage = furi_record_open(RECORD_STORAGE);
    DialogsApp* dialogs = furi_record_open(RECORD_DIALOGS);

    File* out = storage_file_alloc(storage);
    size_t total = 0;
    bool ok = storage_file_open(out, OUT_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS);

    if(ok) {
        const char* hdr = "# Decrypted KeeLoq keystore (KEY:TYPE:NAME)\n";
        storage_file_write(out, hdr, strlen(hdr));
        for(size_t i = 0; i < COUNT_OF(KEELOQ_INPUTS); i++) {
            FuriString* mk = furi_string_alloc();
            furi_string_printf(mk, "# === SOURCE: %s ===\n", KEELOQ_INPUTS[i]);
            storage_file_write(out, furi_string_get_cstr(mk), furi_string_size(mk));
            furi_string_free(mk);
            total += keeloq_dump_file(KEELOQ_INPUTS[i], out);
        }
        storage_file_close(out);
    } else {
        FURI_LOG_E(TAG, "cannot open output %s", OUT_PATH);
    }
    storage_file_free(out);

    /* Non-blocking: no result dialog (keeps the CLI/serial free for automation).
     * The plaintext is already on the SD at OUT_PATH. */
    UNUSED(dialogs);
    FURI_LOG_I(TAG, "wrote %u keys to %s (ok=%d)", (unsigned)total, OUT_PATH, (int)ok);

    furi_record_close(RECORD_DIALOGS);
    furi_record_close(RECORD_STORAGE);
    return 0;
}
