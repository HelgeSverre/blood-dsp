#ifndef BLOOD_UI_FILE_MACOS_H
#define BLOOD_UI_FILE_MACOS_H

/*
 * Blood DSP — macOS side of file input: drag and drop onto an NSView and NSOpenPanel.
 * Used by the standalone view and by the plugin editor view (CLAP, VST3, AUv2, LV2 UI).
 * Compiled only when the plugin takes files (see blood_ui_file.h).
 */

#include "blood_ui_file.h"

#ifdef BLOOD_PLUGIN_FILE_INPUT
#import <Cocoa/Cocoa.h>

/* Makes `view` a destination for file drags. Its class must answer draggingEntered: and performDragOperation:. */
static inline void blood_mac_file_register_drop(NSView *view) {
    [view registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
}

/* The first dragged file of an accepted type, or nil. */
static inline NSURL *blood_mac_file_first_url(id<NSDraggingInfo> info) {
    NSPasteboard *pb = [info draggingPasteboard];
    NSArray<NSURL *> *urls = [pb readObjectsForClasses:@[[NSURL class]]
                                               options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    for (NSURL *u in urls) {
        const char *fs = [u fileSystemRepresentation];
        if (fs && blood_ui_file_type_ok(fs)) return u;
    }
    return nil;
}

/* For draggingEntered: / draggingUpdated:. */
static inline NSDragOperation blood_mac_file_drag_operation(id<NSDraggingInfo> info) {
    return blood_mac_file_first_url(info) ? NSDragOperationCopy : NSDragOperationNone;
}

/* For performDragOperation:. Call with whatever lock guards the shared handle already held. */
static inline BOOL blood_mac_file_perform_drop(uint64_t shared_handle, id<NSDraggingInfo> info) {
    NSURL *u = blood_mac_file_first_url(info);
    if (!u) return NO;
    return blood_ui_file_deliver_path(shared_handle, [u fileSystemRepresentation], "drop") == BLOOD_FILE_ACCEPTED;
}

/*
 * Shows the open panel without blocking the caller (plugin hosts keep running). `deliver` is
 * called on the main thread with the chosen path, or with NULL when the user cancelled.
 */
static inline void blood_mac_file_open_panel(NSWindow *parent, void (^deliver)(const char *path)) {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    if (!blood_ui_file_type_ok_in("x.*", BLOOD_PLUGIN_FILE_TYPES) && strchr(BLOOD_PLUGIN_FILE_TYPES, '*') == NULL) {
        NSArray<NSString *> *types = [@BLOOD_PLUGIN_FILE_TYPES componentsSeparatedByString:@","];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        /* The UTType replacement needs macOS 11 and another framework; extensions are all we have. */
        panel.allowedFileTypes = types;
#pragma clang diagnostic pop
    }
    void (^done)(NSModalResponse) = ^(NSModalResponse resp) {
        NSURL *u = (resp == NSModalResponseOK) ? panel.URL : nil;
        deliver(u ? [u fileSystemRepresentation] : NULL);
    };
    if (parent) {
        [panel beginSheetModalForWindow:parent completionHandler:done];
    } else {
        [panel beginWithCompletionHandler:done];
    }
}

#endif /* BLOOD_PLUGIN_FILE_INPUT */
#endif /* BLOOD_UI_FILE_MACOS_H */
