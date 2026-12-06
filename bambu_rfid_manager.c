#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/widget.h>
#include <gui/modules/text_box.h>
#include <dialogs/dialogs.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <nfc/nfc_device.h>
#include <nfc/nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_poller.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>
#include <string.h>
#include <stdio.h>
#include "bambu_keys.h"
#include "bambu_filaments.h"

#define LIBRARY_DIR EXT_PATH("apps_data/bambu_rfid_manager")
#define SETTINGS_PATH LIBRARY_DIR "/settings.ff"
#define NFC_DIR EXT_PATH("nfc")

typedef enum {
    MenuRead,
    MenuWrite,
    MenuClone,
    MenuLibrary,
    MenuSavedTags,
    MenuSettings,
} MenuItem;
typedef enum { SettingAutoSave, SettingSaveCurrent, SettingImport, SettingAbout } SettingItem;
typedef enum { SavedView, SavedWrite, SavedDelete } SavedAction;
typedef enum { ScanEventSuccess = 1, ScanEventFailed, ScanEventUnsupported } ScanEvent;

typedef struct {
    ViewDispatcher* dispatcher;
    Submenu* menu;
    Submenu* settings_menu;
    Submenu* saved_menu;
    Widget* scan_view;
    Widget* write_preview;
    TextBox* details_view;
    DialogsApp* dialogs;
    Storage* storage;
    NfcDevice* device;
    FuriString* path;
    FuriString* message;
    bool loaded;
    bool last_scan_saved;
    bool auto_save;
    bool clone_after_scan;
    Nfc* nfc;
    NfcPoller* poller;
    MfClassicDeviceKeys* scan_keys;
    uint8_t next_sector;
    uint8_t current_view;
} AppState;

static void show_details(AppState* app);
static void write_clone(AppState* app);
static void show_write_preview(AppState* app);

static void show_message(AppState* app, const char* title, const char* body) {
    DialogMessage* dialog = dialog_message_alloc();
    dialog_message_set_header(dialog, title, 64, 2, AlignCenter, AlignTop);
    dialog_message_set_text(dialog, body, 64, 31, AlignCenter, AlignCenter);
    dialog_message_set_buttons(dialog, NULL, "OK", NULL);
    dialog_message_show(app->dialogs, dialog);
    dialog_message_free(dialog);
}

static uint16_t read_le16(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static const char* classic_type_name(MfClassicType type) {
    switch(type) {
    case MfClassicTypeMini: return "Mini";
    case MfClassicType1k: return "1K";
    case MfClassicType4k: return "4K";
    default: return "Unknown";
    }
}

static void copy_ascii(char* out, size_t out_size, const uint8_t* in, size_t max_len) {
    size_t i = 0;
    while(i < max_len && i + 1 < out_size && in[i] >= 32 && in[i] <= 126) {
        out[i] = (char)in[i];
        i++;
    }
    out[i] = 0;
}

static bool valid_bambu(const MfClassicData* data) {
    if(data->type != MfClassicType1k) return false;
    const uint8_t* ids = data->block[1].data;
    if(ids[8] != 'G' || ids[9] != 'F') return false;
    const uint8_t* type = data->block[2].data;
    if(type[0] < 'A' || type[0] > 'Z') return false;
    // These blocks must be present in a modern NFC dump. This is format detection,
    // not cryptographic verification of Bambu's signature.
    const uint8_t required[] = {1, 2, 4, 5, 6, 8, 10, 12, 14};
    for(size_t i = 0; i < COUNT_OF(required); i++) {
        if(!mf_classic_is_block_read(data, required[i])) return false;
    }
    return true;
}

static void describe_filament(const MfClassicData* data, char* type, size_t type_len,
                              char* color, size_t color_len) {
    char variant_id[8];
    copy_ascii(type, type_len, data->block[4].data, 16);
    copy_ascii(variant_id, sizeof(variant_id), data->block[1].data, 7);
    const BambuFilamentInfo* filament = bambu_lookup_filament(variant_id);
    if(filament) {
        snprintf(color, color_len, "%s", filament->color_name);
    } else {
        const uint8_t* rgb = data->block[5].data;
        snprintf(color, color_len, "#%02X%02X%02X", rgb[0], rgb[1], rgb[2]);
    }
}

static bool library_item_loader(
    FuriString* path, void* context, uint8_t** icon, FuriString* item_name) {
    UNUSED(context);
    UNUSED(icon);
    NfcDevice* item = nfc_device_alloc();
    if(nfc_device_load(item, furi_string_get_cstr(path)) &&
       nfc_device_get_protocol(item) == NfcProtocolMfClassic) {
        const MfClassicData* data = nfc_device_get_data(item, NfcProtocolMfClassic);
        if(valid_bambu(data)) {
            char type[17], color[40];
            describe_filament(data, type, sizeof(type), color, sizeof(color));
            furi_string_printf(item_name, "%s %s", type, color);
        }
    }
    nfc_device_free(item);
    return false;
}

static bool save_current(AppState* app) {
    if(!app->loaded) return false;
    size_t uid_len = 0;
    const uint8_t* uid = nfc_device_get_uid(app->device, &uid_len);
    if(!uid || uid_len != 4) return false;
    const MfClassicData* data = nfc_device_get_data(app->device, NfcProtocolMfClassic);
    char type[17], color[40], filename[80];
    describe_filament(data, type, sizeof(type), color, sizeof(color));
    snprintf(filename, sizeof(filename), "%s_%s_%02X%02X%02X%02X",
             type, color, uid[0], uid[1], uid[2], uid[3]);
    for(size_t i = 0; filename[i]; i++) {
        char c = filename[i];
        if(!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
             (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            filename[i] = '_';
        }
    }
    furi_string_printf(app->message, LIBRARY_DIR "/%s.nfc", filename);
    storage_common_mkdir(app->storage, LIBRARY_DIR);
    return nfc_device_save(app->device, furi_string_get_cstr(app->message));
}

static void load_settings(AppState* app) {
    app->auto_save = true;
    FlipperFormat* settings = flipper_format_file_alloc(app->storage);
    if(flipper_format_file_open_existing(settings, SETTINGS_PATH)) {
        flipper_format_read_bool(settings, "AutoSave", &app->auto_save, 1);
    }
    flipper_format_free(settings);
}

static bool store_settings(AppState* app) {
    storage_common_mkdir(app->storage, LIBRARY_DIR);
    FlipperFormat* settings = flipper_format_file_alloc(app->storage);
    bool ok = flipper_format_file_open_always(settings, SETTINGS_PATH) &&
              flipper_format_write_bool(settings, "AutoSave", &app->auto_save, 1);
    flipper_format_free(settings);
    return ok;
}

static NfcCommand scan_callback(NfcGenericEvent event, void* context) {
    AppState* app = context;
    if(event.protocol != NfcProtocolMfClassic || !event.event_data) return NfcCommandStop;
    MfClassicPollerEvent* scan_event = event.event_data;
    if(scan_event->type == MfClassicPollerEventTypeRequestMode) {
        const MfClassicData* detected = nfc_poller_get_data(app->poller);
        size_t uid_len = 0;
        const uint8_t* uid = mf_classic_get_uid(detected, &uid_len);
        if(detected->type != MfClassicType1k || !uid || uid_len != 4) {
            view_dispatcher_send_custom_event(app->dispatcher, ScanEventUnsupported);
            return NfcCommandStop;
        }
        bambu_derive_keys_from_uid(uid, uid_len, app->scan_keys);
        app->next_sector = 0;
        scan_event->data->poller_mode.mode = MfClassicPollerModeRead;
    } else if(scan_event->type == MfClassicPollerEventTypeRequestReadSector) {
        MfClassicPollerEventDataReadSectorRequest* req =
            &scan_event->data->read_sector_request_data;
        if(app->next_sector < 16) {
            req->sector_num = app->next_sector;
            req->key = app->scan_keys->key_a[app->next_sector];
            req->key_type = MfClassicKeyTypeA;
            req->key_provided = true;
            app->next_sector++;
        } else {
            req->key_provided = false;
        }
    } else if(scan_event->type == MfClassicPollerEventTypeSuccess) {
        nfc_device_clear(app->device);
        nfc_device_set_data(app->device, NfcProtocolMfClassic, nfc_poller_get_data(app->poller));
        view_dispatcher_send_custom_event(app->dispatcher, ScanEventSuccess);
        return NfcCommandStop;
    } else if(scan_event->type == MfClassicPollerEventTypeFail ||
              scan_event->type == MfClassicPollerEventTypeCardLost) {
        view_dispatcher_send_custom_event(app->dispatcher, ScanEventFailed);
        return NfcCommandStop;
    }
    return NfcCommandContinue;
}

static void stop_scan(AppState* app) {
    if(app->poller) {
        nfc_poller_stop(app->poller);
        nfc_poller_free(app->poller);
        app->poller = NULL;
    }
    if(app->nfc) {
        nfc_free(app->nfc);
        app->nfc = NULL;
    }
    free(app->scan_keys);
    app->scan_keys = NULL;
}

static void start_scan(AppState* app) {
    app->scan_keys = malloc(sizeof(MfClassicDeviceKeys));
    app->nfc = nfc_alloc();
    app->poller = nfc_poller_alloc(app->nfc, NfcProtocolMfClassic);
    view_dispatcher_switch_to_view(app->dispatcher, 1);
    app->current_view = 1;
    nfc_poller_start(app->poller, scan_callback, app);
}

static bool scan_event_callback(void* context, uint32_t event) {
    AppState* app = context;
    if(event < ScanEventSuccess || event > ScanEventUnsupported) return false;
    stop_scan(app);
    view_dispatcher_switch_to_view(app->dispatcher, 0);
    app->current_view = 0;
    if(event == ScanEventSuccess) {
        const MfClassicData* data = nfc_device_get_data(app->device, NfcProtocolMfClassic);
        app->loaded = valid_bambu(data);
        if(app->loaded) {
            app->last_scan_saved = app->auto_save && save_current(app);
            if(app->clone_after_scan) show_write_preview(app);
            else show_details(app);
        } else {
            show_message(app, "Not Bambu", "Tag incomplete or format unrecognized");
        }
    } else if(event == ScanEventUnsupported) {
        show_message(app, "Unsupported tag", "Expected MIFARE Classic 1K / 4-byte UID");
    } else {
        show_message(app, "Scan failed", "Hold spool tag steady and retry");
    }
    app->clone_after_scan = false;
    return true;
}

static bool pick_file(AppState* app, const char* base, bool show_names) {
    DialogsFileBrowserOptions options;
    dialog_file_browser_set_basic_options(&options, ".nfc", NULL);
    options.base_path = base;
    options.skip_assets = true;
    if(show_names) {
        options.item_loader_callback = library_item_loader;
        options.item_loader_context = app;
    }
    furi_string_set(app->path, base);
    if(!dialog_file_browser_show(app->dialogs, app->path, app->path, &options)) return false;
    nfc_device_clear(app->device);
    app->loaded = nfc_device_load(app->device, furi_string_get_cstr(app->path));
    if(!app->loaded || nfc_device_get_protocol(app->device) != NfcProtocolMfClassic) {
        app->loaded = false;
        show_message(app, "Could not open", "Select a MIFARE Classic NFC dump");
        return false;
    }
    const MfClassicData* data = nfc_device_get_data(app->device, NfcProtocolMfClassic);
    if(!valid_bambu(data)) {
        app->loaded = false;
        show_message(app, "Incomplete scan", "Use NFC Read with all sectors, then Save");
        return false;
    }
    return true;
}

static void show_details(AppState* app) {
    if(!app->loaded) {
        show_message(app, "No tag selected", "Import or open a library item first");
        return;
    }
    const MfClassicData* data = nfc_device_get_data(app->device, NfcProtocolMfClassic);
    size_t uid_len = 0;
    const uint8_t* uid = nfc_device_get_uid(app->device, &uid_len);
    char material[17], kind[17], date[17], variant_id[8];
    copy_ascii(variant_id, sizeof(variant_id), data->block[1].data, 7);
    const BambuFilamentInfo* filament = bambu_lookup_filament(variant_id);
    copy_ascii(material, sizeof(material), data->block[4].data, 16);
    copy_ascii(kind, sizeof(kind), data->block[2].data, 16);
    copy_ascii(date, sizeof(date), data->block[12].data, 16);
    const uint8_t* color = data->block[5].data;
    furi_string_printf(
        app->message,
        "Bambu filament\n"
        "Detected: %s %s\n"
        "UID length: %u bytes\n"
        "Type: %s\n"
        "Variant: %s\n"
        "Color: %s\n"
        "Hex: #%02X%02X%02X\n"
        "Code: %s\n"
        "Weight: %u g\n"
        "Nozzle: %u-%u C\n"
        "Dry: %u C / %u h\n"
        "Produced: %s\n"
        "UID: %02X%02X%02X%02X\n"
        "Library: %s\n",
        nfc_device_get_protocol_name(nfc_device_get_protocol(app->device)),
        classic_type_name(data->type),
        (unsigned)uid_len,
        kind,
        material,
        filament ? filament->color_name : "Unknown",
        color[0], color[1], color[2],
        filament ? filament->filament_code : variant_id,
        read_le16(&color[4]),
        read_le16(&data->block[6].data[10]),
        read_le16(&data->block[6].data[8]),
        read_le16(&data->block[6].data[0]),
        read_le16(&data->block[6].data[2]),
        date,
        uid_len == 4 ? uid[0] : 0,
        uid_len == 4 ? uid[1] : 0,
        uid_len == 4 ? uid[2] : 0,
        uid_len == 4 ? uid[3] : 0,
        app->last_scan_saved ? "saved" : "not saved");
    text_box_set_text(app->details_view, furi_string_get_cstr(app->message));
    text_box_set_focus(app->details_view, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->dispatcher, 2);
    app->current_view = 2;
}

static void import_dump(AppState* app) {
    if(!pick_file(app, NFC_DIR, false)) return;
    app->last_scan_saved = save_current(app);
    if(app->last_scan_saved) {
        show_message(app, "Saved", "Added to filament library");
    } else {
        show_message(app, "Save failed", "Check SD card and free space");
    }
}

static void write_clone(AppState* app) {
    if(!app->loaded) {
        show_message(app, "No source", "Open a library item first");
        return;
    }
    const MfClassicData* source = nfc_device_get_data(app->device, NfcProtocolMfClassic);
    size_t source_uid_len = 0;
    const uint8_t* source_uid = nfc_device_get_uid(app->device, &source_uid_len);
    if(source_uid_len != 4 || !source_uid) {
        show_message(app, "Unsupported UID", "Expected 4-byte source UID");
        return;
    }
    for(uint8_t block = 1; block < 64; block++) {
        if(block % 4 != 3 && !mf_classic_is_block_read(source, block)) {
            show_message(app, "Incomplete source", "All data blocks must be read");
            return;
        }
    }
    for(uint8_t sector = 0; sector < 16; sector++) {
        if(!mf_classic_is_key_found(source, sector, MfClassicKeyTypeA)) {
            show_message(app, "Missing keys", "Source needs all 16 sector A keys");
            return;
        }
    }
    DialogMessage* confirm = dialog_message_alloc();
    dialog_message_set_header(confirm, "Experimental write", 64, 2, AlignCenter, AlignTop);
    dialog_message_set_text(confirm, "Place own UID-matched tag.\nWrite data blocks?", 64, 29, AlignCenter, AlignCenter);
    dialog_message_set_buttons(confirm, "Cancel", NULL, "Write");
    DialogMessageButton answer = dialog_message_show(app->dialogs, confirm);
    dialog_message_free(confirm);
    if(answer != DialogMessageButtonRight) return;

    Nfc* nfc = nfc_alloc();
    MfClassicData* target = mf_classic_alloc();
    MfClassicType target_type;
    MfClassicError error = mf_classic_poller_sync_detect_type(nfc, &target_type);
    if(error != MfClassicErrorNone || target_type != MfClassicType1k) {
        show_message(app, "No 1K tag", "Present a compatible target tag");
        goto cleanup;
    }
    MfClassicDeviceKeys* keys = malloc(sizeof(MfClassicDeviceKeys));
    memset(keys, 0, sizeof(*keys));
    for(uint8_t sector = 0; sector < 16; sector++) {
        keys->key_a[sector] = mf_classic_get_key(source, sector, MfClassicKeyTypeA);
        FURI_BIT_SET(keys->key_a_mask, sector);
    }
    error = mf_classic_poller_sync_read(nfc, keys, target);
    free(keys);
    if(error != MfClassicErrorNone && error != MfClassicErrorPartialRead) {
        show_message(app, "Read failed", "Target keys may differ");
        goto cleanup;
    }
    for(uint8_t sector = 0; sector < 16; sector++) {
        if(!mf_classic_is_key_found(target, sector, MfClassicKeyTypeA)) {
            show_message(app, "Target keys differ", "Target needs matching sector A keys");
            goto cleanup;
        }
        for(uint8_t offset = 0; offset < 4; offset++) {
            if(!mf_classic_is_block_read(target, sector * 4 + offset)) {
                show_message(app, "Target incomplete", "Target must be fully readable");
                goto cleanup;
            }
        }
    }
    if(memcmp(source_uid, target->block[0].data, 4) != 0) {
        show_message(app, "UID mismatch", "Clone needs same UID. Nothing written.");
        goto cleanup;
    }
    for(uint8_t sector = 0; sector < 16; sector++) {
        uint8_t trailer = sector * 4 + 3;
        MfClassicSectorTrailer* sec_tr = (MfClassicSectorTrailer*)&target->block[trailer];
        for(uint8_t offset = 0; offset < 3; offset++) {
            uint8_t block = sector * 4 + offset;
            if(block == 0) continue;
            if(!mf_classic_is_allowed_access_data_block(
                   sec_tr, block, MfClassicKeyTypeA, MfClassicActionDataWrite)) {
                show_message(app, "Write protected", "Target data blocks not writable with key A");
                goto cleanup;
            }
        }
    }
    // Block 0 and sector trailers are never written. The target must already
    // have the source UID and matching authentication/access configuration.
    uint8_t blocks_written = 0;
    for(uint8_t block = 1; block < 64; block++) {
        if(block % 4 == 3) continue;
        if(memcmp(source->block[block].data, target->block[block].data, MF_CLASSIC_BLOCK_SIZE) == 0)
            continue;
        uint8_t sector = block / 4;
        MfClassicKey key = mf_classic_get_key(source, sector, MfClassicKeyTypeA);
        MfClassicBlock payload = source->block[block];
        error = mf_classic_poller_sync_write_block(nfc, block, &key, MfClassicKeyTypeA, &payload);
        if(error != MfClassicErrorNone) {
            show_message(app, "Write stopped", "Some blocks may be written. Recheck target.");
            goto cleanup;
        }
        MfClassicBlock verified;
        error = mf_classic_poller_sync_read_block(nfc, block, &key, MfClassicKeyTypeA, &verified);
        if(error != MfClassicErrorNone || memcmp(payload.data, verified.data, sizeof(payload.data))) {
            show_message(app, "Verify failed", "Stop: written data did not read back");
            goto cleanup;
        }
        blocks_written++;
    }
    furi_string_printf(app->message, "%u blocks verified.\nAMS acceptance unknown.", blocks_written);
    show_message(app, "Data copied", furi_string_get_cstr(app->message));
cleanup:
    mf_classic_free(target);
    nfc_free(nfc);
}

static void write_preview_button(GuiButtonType button, InputType type, void* context) {
    if(type != InputTypeShort || button != GuiButtonTypeCenter) return;
    write_clone(context);
}

static void show_write_preview(AppState* app) {
    const MfClassicData* data = nfc_device_get_data(app->device, NfcProtocolMfClassic);
    if(!app->loaded || !valid_bambu(data)) {
        show_message(app, "No source", "Choose a saved Bambu tag");
        return;
    }
    char material[24], color[32];
    describe_filament(data, material, sizeof(material), color, sizeof(color));
    size_t uid_len = 0;
    const uint8_t* uid = nfc_device_get_uid(app->device, &uid_len);
    furi_string_printf(
        app->message, "%s %s\n%s / %s\nUID: %02X%02X%02X%02X\nOwn same-UID target only",
        nfc_device_get_protocol_name(nfc_device_get_protocol(app->device)),
        classic_type_name(data->type), material, color,
        uid_len == 4 ? uid[0] : 0, uid_len == 4 ? uid[1] : 0,
        uid_len == 4 ? uid[2] : 0, uid_len == 4 ? uid[3] : 0);
    widget_reset(app->write_preview);
    widget_add_string_multiline_element(
        app->write_preview, 64, 26, AlignCenter, AlignCenter, FontSecondary,
        furi_string_get_cstr(app->message));
    widget_add_button_element(
        app->write_preview, GuiButtonTypeCenter, "Place target", write_preview_button, app);
    view_dispatcher_switch_to_view(app->dispatcher, 4);
    app->current_view = 4;
}

static void saved_callback(void* context, uint32_t index) {
    AppState* app = context;
    switch(index) {
    case SavedView:
        show_details(app);
        break;
    case SavedWrite:
        show_write_preview(app);
        break;
    case SavedDelete: {
        const char* path = furi_string_get_cstr(app->path);
        if(strncmp(path, LIBRARY_DIR "/", strlen(LIBRARY_DIR) + 1) != 0 ||
           !strstr(path, ".nfc")) {
            show_message(app, "Delete failed", "Choose a saved tag first");
            break;
        }
        DialogMessage* confirm = dialog_message_alloc();
        dialog_message_set_header(confirm, "Delete saved tag?", 64, 2, AlignCenter, AlignTop);
        dialog_message_set_text(confirm, "Remove this saved copy?", 64, 29, AlignCenter, AlignCenter);
        dialog_message_set_buttons(confirm, "Cancel", NULL, "Delete");
        DialogMessageButton answer = dialog_message_show(app->dialogs, confirm);
        dialog_message_free(confirm);
        if(answer != DialogMessageButtonRight) break;
        bool removed = storage_common_remove(app->storage, path) == FSE_OK;
        if(removed) {
            app->loaded = false;
            furi_string_reset(app->path);
            view_dispatcher_switch_to_view(app->dispatcher, 0);
            app->current_view = 0;
        }
        show_message(app, removed ? "Deleted" : "Delete failed",
                     removed ? "Saved copy removed" : "Check SD card");
        break;
    }
    }
}

static void menu_callback(void* context, uint32_t index) {
    AppState* app = context;
    switch(index) {
    case MenuRead:
        app->clone_after_scan = false;
        start_scan(app);
        break;
    case MenuWrite:
        if(pick_file(app, LIBRARY_DIR, true)) {
            app->last_scan_saved = true;
            show_write_preview(app);
        }
        break;
    case MenuClone:
        app->clone_after_scan = true;
        start_scan(app);
        break;
    case MenuLibrary:
        if(pick_file(app, LIBRARY_DIR, true)) {
            app->last_scan_saved = true;
            show_details(app);
        }
        break;
    case MenuSavedTags:
        if(pick_file(app, LIBRARY_DIR, true)) {
            app->last_scan_saved = true;
            view_dispatcher_switch_to_view(app->dispatcher, 5);
            app->current_view = 5;
        }
        break;
    case MenuSettings:
        view_dispatcher_switch_to_view(app->dispatcher, 3);
        app->current_view = 3;
        break;
    }
}

static void settings_callback(void* context, uint32_t index) {
    AppState* app = context;
    switch(index) {
    case SettingAutoSave:
        app->auto_save = !app->auto_save;
        if(store_settings(app)) {
            submenu_change_item_label(app->settings_menu, SettingAutoSave,
                                      app->auto_save ? "Auto save: ON" : "Auto save: OFF");
        } else {
            app->auto_save = !app->auto_save;
            show_message(app, "Settings error", "Could not write to SD card");
        }
        break;
    case SettingSaveCurrent:
        app->last_scan_saved = save_current(app);
        show_message(app, app->last_scan_saved ? "Saved" : "Save failed",
                     app->last_scan_saved ? "Added to Saved Tags" : "Read tag or check SD card");
        break;
    case SettingImport:
        import_dump(app);
        break;
    case SettingAbout:
        show_message(app, "Bambu RFID", "v0.3 / GPL-3.0\nWriting is experimental");
        break;
    }
}

static bool back_callback(void* context) {
    AppState* app = context;
    if(app->poller) {
        stop_scan(app);
        view_dispatcher_switch_to_view(app->dispatcher, 0);
        app->current_view = 0;
        return true;
    }
    if(app->current_view != 0) {
        view_dispatcher_switch_to_view(app->dispatcher, 0);
        app->current_view = 0;
        return true;
    }
    view_dispatcher_stop(app->dispatcher);
    return true;
}

int32_t bambu_rfid_manager_app(void* arg) {
    UNUSED(arg);
    AppState* app = malloc(sizeof(AppState));
    memset(app, 0, sizeof(*app));
    app->dialogs = furi_record_open(RECORD_DIALOGS);
    app->storage = furi_record_open(RECORD_STORAGE);
    load_settings(app);
    Gui* gui = furi_record_open(RECORD_GUI);
    app->device = nfc_device_alloc();
    app->path = furi_string_alloc();
    app->message = furi_string_alloc();
    app->menu = submenu_alloc();
    app->settings_menu = submenu_alloc();
    app->saved_menu = submenu_alloc();
    app->scan_view = widget_alloc();
    app->write_preview = widget_alloc();
    app->details_view = text_box_alloc();
    text_box_set_font(app->details_view, TextBoxFontText);
    widget_add_string_multiline_element(
        app->scan_view, 64, 30, AlignCenter, AlignCenter, FontSecondary,
        "Scanning...\nHold spool tag\nnear Flipper\nBack to cancel");
    submenu_add_item(app->menu, "Read RFID Tag", MenuRead, menu_callback, app);
    submenu_add_item(app->menu, "Write RFID Tag", MenuWrite, menu_callback, app);
    submenu_add_item(app->menu, "Clone RFID Tag", MenuClone, menu_callback, app);
    submenu_add_item(app->menu, "Filament Library", MenuLibrary, menu_callback, app);
    submenu_add_item(app->menu, "Saved Tags", MenuSavedTags, menu_callback, app);
    submenu_add_item(app->menu, "Settings", MenuSettings, menu_callback, app);
    submenu_add_item(app->settings_menu, app->auto_save ? "Auto save: ON" : "Auto save: OFF",
                     SettingAutoSave, settings_callback, app);
    submenu_add_item(app->settings_menu, "Save current tag", SettingSaveCurrent, settings_callback, app);
    submenu_add_item(app->settings_menu, "Import NFC file", SettingImport, settings_callback, app);
    submenu_add_item(app->settings_menu, "About", SettingAbout, settings_callback, app);
    submenu_add_item(app->saved_menu, "View details", SavedView, saved_callback, app);
    submenu_add_item(app->saved_menu, "Write this tag", SavedWrite, saved_callback, app);
    submenu_add_item(app->saved_menu, "Delete tag", SavedDelete, saved_callback, app);
    app->dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->dispatcher, back_callback);
    view_dispatcher_set_custom_event_callback(app->dispatcher, scan_event_callback);
    view_dispatcher_attach_to_gui(app->dispatcher, gui, ViewDispatcherTypeFullscreen);
    view_dispatcher_add_view(app->dispatcher, 0, submenu_get_view(app->menu));
    view_dispatcher_add_view(app->dispatcher, 1, widget_get_view(app->scan_view));
    view_dispatcher_add_view(app->dispatcher, 2, text_box_get_view(app->details_view));
    view_dispatcher_add_view(app->dispatcher, 3, submenu_get_view(app->settings_menu));
    view_dispatcher_add_view(app->dispatcher, 4, widget_get_view(app->write_preview));
    view_dispatcher_add_view(app->dispatcher, 5, submenu_get_view(app->saved_menu));
    view_dispatcher_switch_to_view(app->dispatcher, 0);
    app->current_view = 0;
    view_dispatcher_run(app->dispatcher);
    view_dispatcher_remove_view(app->dispatcher, 0);
    view_dispatcher_remove_view(app->dispatcher, 1);
    view_dispatcher_remove_view(app->dispatcher, 2);
    view_dispatcher_remove_view(app->dispatcher, 3);
    view_dispatcher_remove_view(app->dispatcher, 4);
    view_dispatcher_remove_view(app->dispatcher, 5);
    stop_scan(app);
    view_dispatcher_free(app->dispatcher);
    widget_free(app->scan_view);
    widget_free(app->write_preview);
    text_box_free(app->details_view);
    submenu_free(app->menu);
    submenu_free(app->settings_menu);
    submenu_free(app->saved_menu);
    furi_string_free(app->message);
    furi_string_free(app->path);
    nfc_device_free(app->device);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_DIALOGS);
    free(app);
    return 0;
}
