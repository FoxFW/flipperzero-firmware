#include "../nfc_app_i.h"

#define NFC_KEYS_SAVE_MAX (2 * MF_CLASSIC_TOTAL_SECTORS_MAX)

typedef struct {
    MfClassicKey key;
    bool known;
} NfcKeyToSave;

static size_t nfc_scene_mf_classic_keys_save_collect(
    const MfClassicData* data,
    NfcKeyToSave* keys) {
    size_t count = 0;
    const uint8_t sectors = mf_classic_get_total_sectors_num(data->type);

    for(uint8_t i = 0; i < sectors * 2; i++) {
        const uint8_t sector = i / 2;
        const MfClassicKeyType key_type = (i % 2) ? MfClassicKeyTypeB : MfClassicKeyTypeA;
        if(!mf_classic_is_key_found(data, sector, key_type)) continue;

        const MfClassicKey key = mf_classic_get_key(data, sector, key_type);
        size_t j = 0;
        while(j < count && memcmp(&keys[j].key, &key, sizeof(key)) != 0) j++;
        if(j == count) keys[count++].key = key;
    }

    return count;
}

static void nfc_scene_mf_classic_keys_save_mark_known(
    const char* path,
    NfcKeyToSave* keys,
    size_t count) {
    if(!keys_dict_check_presence(path)) return;

    KeysDict* dict = keys_dict_alloc(path, KeysDictModeOpenExisting, sizeof(MfClassicKey));
    MfClassicKey key;
    while(keys_dict_get_next_key(dict, key.data, sizeof(key))) {
        for(size_t i = 0; i < count; i++) {
            if(memcmp(&keys[i].key, &key, sizeof(key)) == 0) keys[i].known = true;
        }
    }
    keys_dict_free(dict);
}

void nfc_scene_mf_classic_keys_save_on_enter(void* context) {
    NfcApp* instance = context;
    const MfClassicData* data = nfc_device_get_data(instance->nfc_device, NfcProtocolMfClassic);

    nfc_show_loading_popup(instance, true);

    NfcKeyToSave* keys = malloc(sizeof(NfcKeyToSave) * NFC_KEYS_SAVE_MAX);
    const size_t count = nfc_scene_mf_classic_keys_save_collect(data, keys);
    nfc_scene_mf_classic_keys_save_mark_known(NFC_APP_MF_CLASSIC_DICT_USER_PATH, keys, count);
    nfc_scene_mf_classic_keys_save_mark_known(NFC_APP_MF_CLASSIC_DICT_SYSTEM_PATH, keys, count);

    size_t added = 0;
    size_t known = 0;
    bool failed = false;
    KeysDict* dict = keys_dict_alloc(
        NFC_APP_MF_CLASSIC_DICT_USER_PATH, KeysDictModeOpenAlways, sizeof(MfClassicKey));
    for(size_t i = 0; i < count && !failed; i++) {
        if(keys[i].known) {
            known++;
        } else if(keys_dict_add_key(dict, keys[i].key.data, sizeof(MfClassicKey))) {
            added++;
        } else {
            failed = true;
        }
    }
    keys_dict_free(dict);
    free(keys);

    nfc_show_loading_popup(instance, false);

    Popup* popup = instance->popup;
    const char* header = failed ? "Save Failed" : added ? "Keys Saved" : "Nothing to Add";
    popup_set_header(popup, header, 64, 12, AlignCenter, AlignCenter);
    nfc_text_store_set(
        instance, "New keys: %u\nAlready known: %u", (unsigned)added, (unsigned)known);
    popup_set_text(popup, instance->text_store, 64, 38, AlignCenter, AlignCenter);
    notification_message(
        instance->notifications, failed ? &sequence_error : &sequence_success);
    view_dispatcher_switch_to_view(instance->view_dispatcher, NfcViewPopup);
}

bool nfc_scene_mf_classic_keys_save_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void nfc_scene_mf_classic_keys_save_on_exit(void* context) {
    NfcApp* instance = context;

    popup_reset(instance->popup);
    nfc_text_store_clear(instance);
}
