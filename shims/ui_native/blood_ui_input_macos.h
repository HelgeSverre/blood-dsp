/* Turns AppKit events into the modifier bits and key codes the editor ABI uses. The plugin view and
 * the standalone window share it, so a shortcut behaves the same in both.
 * Tested by scripts/verify/gui_input_macos_test.m. */
#ifndef BLOOD_UI_INPUT_MACOS_H
#define BLOOD_UI_INPUT_MACOS_H

#import <AppKit/AppKit.h>
#include <stdbool.h>
#include <stdint.h>
#include "blood_dsp_ui_v1.h"

/* The MOD_* bits of blood_dsp_ui.scene. */
static inline uint32_t blood_ui_mods_from_event(NSEvent *ev) {
    uint32_t m = 0u;
    NSEventModifierFlags f = ev.modifierFlags;
    if (f & NSEventModifierFlagShift)   m |= 1u << 0; /* MOD_SHIFT */
    if (f & NSEventModifierFlagControl) m |= 1u << 1; /* MOD_CTRL  */
    if (f & NSEventModifierFlagOption)  m |= 1u << 2; /* MOD_ALT   */
    if (f & NSEventModifierFlagCommand) m |= 1u << 3; /* MOD_CMD   */
    return m;
}

/* Writes the BLOOD_KEY_* code and, for BLOOD_KEY_CHAR, the character. Returns false for a key the
 * editor must not see. With Cmd held only undo, redo and select-all (Z, Y, A) are offered; every
 * other Cmd shortcut belongs to the host. */
static inline bool blood_ui_key_from_event(NSEvent *ev, uint32_t *out_kind, uint32_t *out_cp) {
    if (!ev) return false;
    bool has_cmd  = (ev.modifierFlags & NSEventModifierFlagCommand) != 0;
    bool has_ctrl = (ev.modifierFlags & NSEventModifierFlagControl) != 0;
    uint32_t kind = BLOOD_KEY_CHAR;
    uint32_t cp = 0u;
    switch (ev.keyCode) {
        case 51:           kind = BLOOD_KEY_BACKSPACE; break;
        case 117:          kind = BLOOD_KEY_DELETE; break;
        case 115:          kind = BLOOD_KEY_HOME; break;
        case 119:          kind = BLOOD_KEY_END; break;
        case 36: case 76:  kind = BLOOD_KEY_ENTER; break;
        case 53:           kind = BLOOD_KEY_ESCAPE; break;
        case 126:          kind = BLOOD_KEY_UP; break;
        case 125:          kind = BLOOD_KEY_DOWN; break;
        case 123:          kind = BLOOD_KEY_LEFT; break;
        case 124:          kind = BLOOD_KEY_RIGHT; break;
        case 48:           kind = BLOOD_KEY_TAB; break;
        default: {
            NSString *chars = (has_cmd || has_ctrl) ? ev.charactersIgnoringModifiers : ev.characters;
            if (chars.length == 0) chars = ev.characters;
            if (chars.length == 0) return false;
            unichar ch = [chars characterAtIndex:0];
            if (ch < 32 || ch > 126) return false;
            cp = (uint32_t)ch;
            break;
        }
    }
    if (has_cmd) {
        bool is_plugin_cmd = (kind == BLOOD_KEY_CHAR)
            && (cp == 'z' || cp == 'Z' || cp == 'y' || cp == 'Y' || cp == 'a' || cp == 'A');
        if (!is_plugin_cmd) return false;
    }
    *out_kind = kind;
    *out_cp = cp;
    return true;
}

#endif
