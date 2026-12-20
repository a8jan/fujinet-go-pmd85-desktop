/*
 * KeyForward: AppKit keys to the session.
 *
 * A key goes by position: its virtual key code through the session's table
 * (pmd85session_hid_from_macos_keycode), the same on any layout, so a
 * release always names the key its press did. With it goes the character
 * the key typed (event.characters: the layout and Option applied), for the
 * Natural key mode; a dead key types none. The X11 keysym table below is
 * only for a key the position table does not know. The modifiers are keys
 * of the PMD's own (Shift, Ctrl = STOP) and arrive as flagsChanged events,
 * not keyDown/keyUp: their press and release are read from the
 * device-dependent bits of modifierFlags.
 *
 * From fujinet-go-coco-desktop's KeyForward.m.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "KeyForward.h"

/* X11 keysyms */
enum {
    XK_BACKSPACE = 0xFF08, XK_TAB = 0xFF09, XK_RETURN = 0xFF0D, XK_ESCAPE = 0xFF1B,
    XK_HOME = 0xFF50, XK_LEFT = 0xFF51, XK_UP = 0xFF52, XK_RIGHT = 0xFF53,
    XK_DOWN = 0xFF54, XK_PAGE_UP = 0xFF55, XK_PAGE_DOWN = 0xFF56, XK_END = 0xFF57,
    XK_INSERT = 0xFF63, XK_KP_ENTER = 0xFF8D, XK_KP_MULT = 0xFFAA, XK_KP_ADD = 0xFFAB,
    XK_KP_SUB = 0xFFAD, XK_KP_DEC = 0xFFAE, XK_KP_DIV = 0xFFAF, XK_KP_0 = 0xFFB0,
    XK_F1 = 0xFFBE, XK_DELETE = 0xFFFF,
};

static uint32_t keysym_for_char(unichar chr, BOOL keypad)
{
    if (keypad) {
        /* the numeric keypad: its own keys on the PMD ("numpad" setting) */
        if (chr >= '0' && chr <= '9') return XK_KP_0 + (uint32_t)(chr - '0');
        switch (chr) {
        case '*': return XK_KP_MULT;
        case '+': return XK_KP_ADD;
        case '-': return XK_KP_SUB;
        case '.': case ',': return XK_KP_DEC;
        case '/': return XK_KP_DIV;
        case 0x03: case 0x0D: return XK_KP_ENTER;
        default: break;
        }
    }
    switch (chr) {
    case NSUpArrowFunctionKey:    return XK_UP;
    case NSDownArrowFunctionKey:  return XK_DOWN;
    case NSLeftArrowFunctionKey:  return XK_LEFT;
    case NSRightArrowFunctionKey: return XK_RIGHT;
    case NSHomeFunctionKey:       return XK_HOME;
    case NSEndFunctionKey:        return XK_END;
    case NSPageUpFunctionKey:     return XK_PAGE_UP;
    case NSPageDownFunctionKey:   return XK_PAGE_DOWN;
    case NSInsertFunctionKey:
    case NSHelpFunctionKey:       return XK_INSERT;   /* Help sits where Insert is */
    case NSDeleteFunctionKey:     return XK_DELETE;   /* forward delete */
    case 0x7F: case 0x08:         return XK_BACKSPACE;
    case 0x0D: case 0x03:         return XK_RETURN;
    case 0x09: case 0x19:         return XK_TAB;      /* 0x19: Shift+Tab */
    case 0x1B:                    return XK_ESCAPE;
    default:
        /* F1..F12 are the PMD's K0..K11 (the debugger is Option+F12) */
        if (chr >= NSF1FunctionKey && chr <= NSF1FunctionKey + 11)
            return XK_F1 + (uint32_t)(chr - NSF1FunctionKey);
        return 0;
    }
}

/* The character a key typed, for the Natural key mode: event.characters,
 * with the layout and Option applied (Option is how a Mac types @ { [ on
 * many layouts). 0 for none: a dead key, which types nothing until the next
 * key, a control character, an AppKit function key. */
static uint32_t typed_char(NSEvent *event)
{
    if (event.modifierFlags & (NSEventModifierFlagControl | NSEventModifierFlagCommand))
        return 0;   /* by position then */
    NSString *chars = event.characters;
    if (chars.length != 1) return 0;
    const unichar c = [chars characterAtIndex:0];
    if (c < 0x20 || c == 0x7F) return 0;
    if (c >= 0xF700 && c <= 0xF8FF) return 0;
    if (c >= 0xD800 && c <= 0xDFFF) return 0;
    return c;
}

BOOL PmdKeyFromEvent(NSEvent *event, unsigned *usage, uint32_t *keysym, uint32_t *unicode)
{
    /* The key by position (the session's table of Apple's virtual key
     * codes); the keysym only for a key the table has no position for. */
    *usage = event.keyCode == 0x72 /* kVK_Help, where Insert is */
                 ? 0x49 : pmd85session_hid_from_macos_keycode(event.keyCode);
    *unicode = typed_char(event);
    *keysym = 0;
    if (!*usage) {
        NSString *chars = event.charactersIgnoringModifiers;
        const unichar chr = chars.length ? [chars characterAtIndex:0] : 0;
        const BOOL keypad = (event.modifierFlags & NSEventModifierFlagNumericPad) != 0 &&
                            !(chr >= 0xF700 && chr <= 0xF8FF);   /* arrows report keypad too */
        *keysym = keysym_for_char(chr, keypad);
        if (!*keysym && chr >= 0x20 && chr < 0x7F) *keysym = chr;
    }
    return *usage != 0 || *keysym != 0;
}

void PmdForwardKey(pmd85session *session, NSEvent *event, int down)
{
    unsigned usage = 0;
    uint32_t keysym = 0, unicode = 0;

    if (!session) return;
    if (down && (event.modifierFlags & NSEventModifierFlagCommand))
        return;   /* the app's (or the system's), not the PMD's */
    if (down && event.isARepeat)
        return;   /* the PMD repeats by itself */
    if (down && (event.modifierFlags & NSEventModifierFlagOption) &&
        (event.keyCode == 111 /* kVK_F12 */ || event.keyCode == 101 /* kVK_F9 */))
        return;   /* Option+F12 the debugger's, Option+F9 the Controllers window's */
    if (!PmdKeyFromEvent(event, &usage, &keysym, &unicode))
        return;
    pmd85session_key_event(session, down, usage, keysym, unicode);
}

/* The modifiers' positions (USB HID usages). */
enum {
    HID_LCTRL = 0xE0, HID_LSHIFT = 0xE1, HID_LALT = 0xE2, HID_LGUI = 0xE3,
    HID_RCTRL = 0xE4, HID_RSHIFT = 0xE5, HID_RALT = 0xE6, HID_RGUI = 0xE7,
};

/* The device-dependent modifier bits (IOKit's NX_DEVICE*KEYMASK) say which
 * side is down. */
enum {
    DEV_LCTL = 0x0001, DEV_LSHIFT = 0x0002, DEV_RSHIFT = 0x0004, DEV_LCMD = 0x0008,
    DEV_RCMD = 0x0010, DEV_LALT = 0x0020, DEV_RALT = 0x0040, DEV_RCTL = 0x2000,
};

void PmdForwardModifier(pmd85session *session, NSEvent *event)
{
    unsigned usage;
    unsigned bit;
    const NSUInteger flags = event.modifierFlags;

    if (!session) return;
    switch (event.keyCode) {
    case 56: usage = HID_LSHIFT; bit = DEV_LSHIFT; break;
    case 60: usage = HID_RSHIFT; bit = DEV_RSHIFT; break;
    case 59: usage = HID_LCTRL;  bit = DEV_LCTL;   break;
    case 62: usage = HID_RCTRL;  bit = DEV_RCTL;   break;
    case 58: usage = HID_LALT;   bit = DEV_LALT;   break;
    case 61: usage = HID_RALT;   bit = DEV_RALT;   break;
    case 55: usage = HID_LGUI;   bit = DEV_LCMD;   break;
    case 54: usage = HID_RGUI;   bit = DEV_RCMD;   break;
    default: return;   /* Caps Lock, Fn: not the PMD's */
    }
    const int down = (flags & bit) != 0;
    const BOOL command = usage == HID_LGUI || usage == HID_RGUI;
    if (down && command) {
        /* With Command held AppKit sends no key-up for a letter let go, so
         * nothing held before it may outlive it: let go of everything, then
         * hold Command (the PMD's keyboard is ignored while it is). */
        pmd85session_release_all(session);
    }
    pmd85session_key_event(session, down, usage, 0, 0);
    if (!down && command) {
        /* Shift or Ctrl still held when Command goes: the PMD has them again */
        if (flags & DEV_LSHIFT) pmd85session_key_event(session, 1, HID_LSHIFT, 0, 0);
        if (flags & DEV_RSHIFT) pmd85session_key_event(session, 1, HID_RSHIFT, 0, 0);
        if (flags & DEV_LCTL) pmd85session_key_event(session, 1, HID_LCTRL, 0, 0);
        if (flags & DEV_RCTL) pmd85session_key_event(session, 1, HID_RCTRL, 0, 0);
    }
}
