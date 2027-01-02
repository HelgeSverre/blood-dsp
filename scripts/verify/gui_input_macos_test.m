/* Checks shims/ui_native/blood_ui_input_macos.h with made-up NSEvents: modifier bits, editing keys,
 * and which Cmd shortcuts reach the editor. Opens no window and posts no event.
 *
 *   cc -fobjc-arc -Wall -Wextra -Werror -I shims/include -I shims/ui_native \
 *     scripts/verify/gui_input_macos_test.m -framework AppKit -o t && ./t
 */
#include <stdio.h>
#import "blood_ui_input_macos.h"

static int g_failed = 0;

static void check(const char *what, bool ok) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) g_failed++;
}

static NSEvent *key(unsigned short code, NSString *chars, NSString *plain, NSEventModifierFlags mods) {
    return [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:mods timestamp:0
                        windowNumber:0 context:nil characters:chars charactersIgnoringModifiers:plain
                           isARepeat:NO keyCode:code];
}

static bool gives(NSEvent *ev, uint32_t kind, uint32_t cp) {
    uint32_t k = 99u, c = 99u;
    return blood_ui_key_from_event(ev, &k, &c) && k == kind && c == cp;
}

static bool withheld(NSEvent *ev) {
    uint32_t k = 99u, c = 99u;
    return !blood_ui_key_from_event(ev, &k, &c) && k == 99u && c == 99u;
}

int main(void) {
    @autoreleasepool {
        check("no modifier", blood_ui_mods_from_event(key(0, @"a", @"a", 0)) == 0u);
        check("Shift is bit 0", blood_ui_mods_from_event(key(0, @"A", @"A", NSEventModifierFlagShift)) == 1u);
        check("Control is bit 1", blood_ui_mods_from_event(key(0, @"\x01", @"a", NSEventModifierFlagControl)) == 2u);
        check("Option is bit 2", blood_ui_mods_from_event(key(0, @"a", @"a", NSEventModifierFlagOption)) == 4u);
        check("Command is bit 3", blood_ui_mods_from_event(key(0, @"a", @"a", NSEventModifierFlagCommand)) == 8u);

        check("plain character", gives(key(0, @"a", @"a", 0), BLOOD_KEY_CHAR, 'a'));
        check("backspace", gives(key(51, @"\x7f", @"\x7f", 0), BLOOD_KEY_BACKSPACE, 0u));
        check("forward delete", gives(key(117, @"\uF728", @"\uF728", 0), BLOOD_KEY_DELETE, 0u));
        check("Home", gives(key(115, @"\uF729", @"\uF729", 0), BLOOD_KEY_HOME, 0u));
        check("End", gives(key(119, @"\uF72B", @"\uF72B", 0), BLOOD_KEY_END, 0u));
        check("keypad Enter", gives(key(76, @"\x03", @"\x03", 0), BLOOD_KEY_ENTER, 0u));
        check("Control gives the letter, not the control code",
              gives(key(6, @"\x1a", @"z", NSEventModifierFlagControl), BLOOD_KEY_CHAR, 'z'));
        check("F5 is withheld", withheld(key(96, @"\uF708", @"\uF708", 0)));

        check("Cmd+Z reaches the editor", gives(key(6, @"z", @"z", NSEventModifierFlagCommand), BLOOD_KEY_CHAR, 'z'));
        check("Cmd+Shift+Z reaches the editor",
              gives(key(6, @"z", @"Z", NSEventModifierFlagCommand | NSEventModifierFlagShift), BLOOD_KEY_CHAR, 'Z'));
        check("Cmd+Q stays with the host", withheld(key(12, @"q", @"q", NSEventModifierFlagCommand)));
        check("Cmd+Delete stays with the host", withheld(key(51, @"\x7f", @"\x7f", NSEventModifierFlagCommand)));
    }
    return g_failed ? 1 : 0;
}
