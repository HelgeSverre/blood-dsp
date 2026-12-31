#ifndef BLOOD_UI_EXPORT_MACOS_H
#define BLOOD_UI_EXPORT_MACOS_H

/*
 * Blood DSP — macOS side of editor export: NSPasteboard and NSSavePanel.
 * Used by the standalone view and by the plugin editor view (CLAP, VST3, AUv2, LV2 UI).
 * Compiled only when the plugin exports (see blood_ui_export.h). Main thread only.
 */

#include "blood_ui_export.h"

#ifdef BLOOD_PLUGIN_EXPORT
#import <Cocoa/Cocoa.h>

/* Puts UTF-8 text on the general pasteboard. Returns BLOOD_EXPORT_COPIED or BLOOD_EXPORT_FAILED. */
static inline int blood_mac_export_copy_text(const uint8_t *data, uint32_t len) {
    NSString *text = [[NSString alloc] initWithBytes:data length:len encoding:NSUTF8StringEncoding];
    if (!text) return BLOOD_EXPORT_FAILED;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    return [pb setString:text forType:NSPasteboardTypeString] ? BLOOD_EXPORT_COPIED : BLOOD_EXPORT_FAILED;
}

/*
 * Does the platform part of one export taken with blood_ui_export_poll (return value 1) and
 * frees it. Clipboard text is set at once. A file opens the save panel without blocking the
 * caller (plugin hosts keep running); the bytes are written when the user confirms. `done`
 * (may be nil) runs on the main thread when the export has ended either way.
 */
static inline void blood_mac_export_perform(BloodUiExport *e, NSWindow *parent, void (^done)(void)) {
    if (e->kind != BLOOD_EXPORT_SAVE_FILE) {
        blood_ui_export_log(e, blood_mac_export_copy_text(e->data, e->len), NULL);
        blood_ui_export_free(e);
        if (done) done();
        return;
    }
    /* The panel outlives this call: it owns a copy of the export. */
    BloodUiExport held = *e;
    NSData *bytes = [NSData dataWithBytesNoCopy:held.data length:held.len freeWhenDone:YES];
    held.data = NULL;
    e->data = NULL;
    blood_ui_export_free(e);

    NSSavePanel *panel = [NSSavePanel savePanel];
    NSString *name = [NSString stringWithUTF8String:held.name];
    if (name.length > 0) panel.nameFieldStringValue = name;
    panel.canCreateDirectories = YES;
    const char *ext = blood_ui_export_extension(held.name);
    if (ext[0]) {
        NSString *ext_s = [NSString stringWithUTF8String:ext];
        if (ext_s) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
            /* The UTType replacement needs macOS 11 and another framework; the extension is all we have. */
            panel.allowedFileTypes = @[ext_s];
#pragma clang diagnostic pop
        }
    }
    void (^finish)(NSModalResponse) = ^(NSModalResponse resp) {
        BloodUiExport report = held;
        report.len = (uint32_t)bytes.length;
        NSURL *u = (resp == NSModalResponseOK) ? panel.URL : nil;
        int rc = BLOOD_EXPORT_CANCELLED;
        if (u) rc = [bytes writeToURL:u atomically:YES] ? BLOOD_EXPORT_SAVED : BLOOD_EXPORT_FAILED;
        blood_ui_export_log(&report, rc, u ? [u fileSystemRepresentation] : NULL);
        if (done) done();
    };
    if (parent) {
        [panel beginSheetModalForWindow:parent completionHandler:finish];
    } else {
        [panel beginWithCompletionHandler:finish];
    }
}

#endif /* BLOOD_PLUGIN_EXPORT */
#endif /* BLOOD_UI_EXPORT_MACOS_H */
