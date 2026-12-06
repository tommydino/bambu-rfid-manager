#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/widget.h>
#include <dialogs/dialogs.h>
#include <storage/storage.h>
#include <nfc/nfc_device.h>
#include <nfc/nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_poller.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>
#include <string.h>
#include "bambu_keys.h"

#define LIBRARY_DIR EXT_PATH("apps_data/bambu_rfid_manager")
#define NFC_DIR EXT_PATH("nfc")

typedef enum { MenuScan, MenuSave, MenuImport, MenuLibrary, MenuDetails, MenuWrite, MenuHelp } MenuItem;
typedef enum { ScanEventSuccess = 1, ScanEventFailed, ScanEventUnsupported } ScanEvent;

typedef struct {
    ViewDispatcher* dispatcher;
    Submenu* menu;
    Widget* scan_view;
    DialogsApp* dialogs;
    Storage* storage;
    NfcDevice* device;
    FuriString* path;
    FuriString* message;
    bool loaded;
    Nfc* nfc;
    NfcPoller* poller;
    MfClassicDeviceKeys* scan_keys;
    uint8_t next_sector;
} AppState;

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

static bool save_current(AppState* app) {
    if(!app->loaded) return false;
    size_t uid_len = 0;
    const uint8_t* uid = nfc_device_get_uid(app->device, &uid_len);
    if(!uid || uid_len != 4) return false;
    furi_string_printf(
        app->message,
        LIBRARY_DIR "/%02X%02X%02X%02X.nfc",
        uid[0], uid[1], uid[2], uid[3]);
    storage_common_mkdir(app->storage, LIBRARY_DIR);
    return nfc_device_save(app->device, furi_string_get_cstr(app->message));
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
    nfc_poller_start(app->poller, scan_callback, app);
}

static bool scan_event_callback(void* context, uint32_t event) {
    AppState* app = context;
    if(event < ScanEventSuccess || event > ScanEventUnsupported) return false;
    stop_scan(app);
    view_dispatcher_switch_to_view(app->dispatcher, 0);
    if(event == ScanEventSuccess) {
        const MfClassicData* data = nfc_device_get_data(app->device, NfcProtocolMfClassic);
        app->loaded = valid_bambu(data);
        if(app->loaded) {
            if(save_current(app)) {
                show_message(app, "Scan saved", "Bambu tag added to library");
            } else {
                show_message(app, "Scan read", "Save failed: check SD card");
            }
        } else {
            show_message(app, "Not Bambu", "Tag incomplete or format unrecognized");
        }
    } else if(event == ScanEventUnsupported) {
        show_message(app, "Unsupported tag", "Expected MIFARE Classic 1K / 4-byte UID");
    } else {
        show_message(app, "Scan failed", "Hold spool tag steady and retry");
    }
    return true;
}

static bool pick_file(AppState* app, const char* base) {
    DialogsFileBrowserOptions options;
    dialog_file_browser_set_basic_options(&options, ".nfc", NULL);
    options.base_path = base;
    options.skip_assets = true;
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
    char material[17], kind[17], date[17];
    copy_ascii(material, sizeof(material), data->block[4].data, 16);
    copy_ascii(kind, sizeof(kind), data->block[2].data, 16);
    copy_ascii(date, sizeof(date), data->block[12].data, 16);
    const uint8_t* color = data->block[5].data;
    furi_string_printf(
        app->message,
        "%s / %s\n#%02X%02X%02X  %ug\nNozzle %u-%u C\nDry %u C / %uh\n%s",
        kind,
        material,
        color[0], color[1], color[2],
        read_le16(&color[4]),
        read_le16(&data->block[6].data[10]),
        read_le16(&data->block[6].data[8]),
        read_le16(&data->block[6].data[0]),
        read_le16(&data->block[6].data[2]),
        date);
    show_message(app, "Filament", furi_string_get_cstr(app->message));
}

static void import_dump(AppState* app) {
    if(!pick_file(app, NFC_DIR)) return;
    if(save_current(app)) {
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
    dialog_message_set_text(confirm, "Own UID-matched tag only.\nMay damage tag data.", 64, 29, AlignCenter, AlignCenter);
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
    if(memcmp(source_uid, target->block[0].data, 4) != 0) {
        show_message(app, "UID mismatch", "Clone needs same UID. Nothing written.");
        goto cleanup;
    }
    // Block 0 and sector trailers are never written. The target must already
    // have the source UID and matching authentication/access configuration.
    for(uint8_t block = 1; block < 64; block++) {
        if(block % 4 == 3) continue;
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
    }
    show_message(app, "Blocks verified", "Re-scan entire tag and test AMS");
cleanup:
    mf_classic_free(target);
    nfc_free(nfc);
}

static void menu_callback(void* context, uint32_t index) {
    AppState* app = context;
    switch(index) {
    case MenuScan: start_scan(app); break;
    case MenuSave: {
        bool saved = save_current(app);
        show_message(app, saved ? "Saved" : "Save failed",
                     saved ? "Scan in filament library" : "Read a tag and check SD card");
        break;
    }
    case MenuImport: import_dump(app); break;
    case MenuLibrary: if(pick_file(app, LIBRARY_DIR)) show_details(app); break;
    case MenuDetails: show_details(app); break;
    case MenuWrite: write_clone(app); break;
    case MenuHelp:
        show_message(app, "Reading tags", "Choose Scan spool, then hold a Bambu tag near Flipper");
        break;
    }
}

static bool back_callback(void* context) {
    AppState* app = context;
    if(app->poller) {
        stop_scan(app);
        view_dispatcher_switch_to_view(app->dispatcher, 0);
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
    Gui* gui = furi_record_open(RECORD_GUI);
    app->device = nfc_device_alloc();
    app->path = furi_string_alloc();
    app->message = furi_string_alloc();
    app->menu = submenu_alloc();
    app->scan_view = widget_alloc();
    widget_add_string_multiline_element(
        app->scan_view, 64, 30, AlignCenter, AlignCenter, FontSecondary,
        "Scanning...\nHold spool tag\nnear Flipper\nBack to cancel");
    submenu_add_item(app->menu, "Scan spool", MenuScan, menu_callback, app);
    submenu_add_item(app->menu, "Save current scan", MenuSave, menu_callback, app);
    submenu_add_item(app->menu, "Import NFC scan", MenuImport, menu_callback, app);
    submenu_add_item(app->menu, "Filament library", MenuLibrary, menu_callback, app);
    submenu_add_item(app->menu, "Tag information", MenuDetails, menu_callback, app);
    submenu_add_item(app->menu, "Write/clone (EXP)", MenuWrite, menu_callback, app);
    submenu_add_item(app->menu, "How to scan", MenuHelp, menu_callback, app);
    app->dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->dispatcher, back_callback);
    view_dispatcher_set_custom_event_callback(app->dispatcher, scan_event_callback);
    view_dispatcher_attach_to_gui(app->dispatcher, gui, ViewDispatcherTypeFullscreen);
    view_dispatcher_add_view(app->dispatcher, 0, submenu_get_view(app->menu));
    view_dispatcher_add_view(app->dispatcher, 1, widget_get_view(app->scan_view));
    view_dispatcher_switch_to_view(app->dispatcher, 0);
    view_dispatcher_run(app->dispatcher);
    view_dispatcher_remove_view(app->dispatcher, 0);
    view_dispatcher_remove_view(app->dispatcher, 1);
    stop_scan(app);
    view_dispatcher_free(app->dispatcher);
    widget_free(app->scan_view);
    submenu_free(app->menu);
    furi_string_free(app->message);
    furi_string_free(app->path);
    nfc_device_free(app->device);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_DIALOGS);
    free(app);
    return 0;
}
