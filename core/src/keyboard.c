/*
 * keyboard: host keys onto the PMD's keyboard in the two key modes, and
 * paste.
 *
 * Every held host key has a slot: the host key (its USB HID usage, the
 * key's position) and what it holds on the PMD -- a PMD key (the HID usage
 * of GPMD85Emulator's key map that drives it) and the PMD's Shift: pressed,
 * released, or the host's. What all the slots and the host's modifiers hold
 * together is worked out after each event, and only the difference goes to
 * the machine, so a release always lets go of what its press held, whatever
 * the layout or the modifiers did in between.
 *
 * POSITIONAL (the default): a host key is the PMD key in its place, with the
 * PMD's own legends -- the place of a US keyboard's key, on any layout
 * (GPMD85Emulator's own "swap Z and Y" decides between QWERTY and QWERTZ).
 *
 * NATURAL: the character a key types is the character the PMD types: the
 * PMD key that has it, with the PMD's Shift up or down as it needs,
 * whatever the host's Shift is doing (on a US keyboard Shift+; is ":", which
 * on the PMD is a key of its own, unshifted). Keys that type no character
 * (arrows, function keys, Enter, Esc, a dead key), and any key with Ctrl or
 * the Super/Command key held, go by position. Alt is the layouts' third
 * level here (AltGr, the Mac's Option: Czech @ { [ ...), so it is kept from
 * the machine, which ignores its keyboard while Alt is held.
 *
 * Paste types characters through the same table: taps the host plays a few
 * frames each (pmd85host_type), with a longer gap after EOL for BASIC to
 * store the line. A key pressed meanwhile stops it.
 *
 * A key bound to a joystick target in the Controllers window (bindings.c)
 * holds that instead -- its slot carries the target, and the joysticks' key
 * source (joy_input.h) is what the bound slots hold -- in both modes.
 *
 * The Controllers window's keyboard is one more holder: the key the mouse
 * holds, and the Shift / STOP it latched for the next key (a mouse holds
 * one key at a time). What the machine's matrix shows held, from whatever
 * holds it, lights the window's caps (pmd85host_key_matrix).
 *
 * After fujinet-go-spectrum-desktop's core/src/input.c (natural_key, the
 * paste's chord taps).
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "pmd85_host.h"
#include "session_internal.h"

#define HK_Y          0x1C
#define HK_Z          0x1D
#define HK_RETURN     0x28
#define HK_GRAVE      0x35   /* WRK */
#define HK_NONUS_BACK 0x64   /* an ISO keyboard's extra key */
#define HK_MOD_FIRST  0xE0   /* L Ctrl, L Shift, L Alt, L GUI, then the right ones */
#define HK_LCTRL      0xE0
#define HK_LSHIFT     0xE1
#define HK_LALT       0xE2
#define HK_LGUI       0xE3
#define HK_RCTRL      0xE4
#define HK_RSHIFT     0xE5
#define HK_RALT       0xE6
#define HK_RGUI       0xE7

/* Paste, in frames (20 ms): a key held, the gap after it, the gap before the
 * same key again (the scan must see it let go), and after EOL. */
#define TAP_HOLD  3
#define GAP_KEY   3
#define GAP_SAME  6
#define GAP_LINE  25

static int zy_swapped(pmd85session *s)
{
    return pmd85session_get_int(s, "exchange_zy", 1) != 0;
}

/* GPMD85Emulator swaps the Y and Z keys' states before it scans (its "swap
 * Z and Y"): a PMD key reached through the table is pressed on the other one
 * then, so the swap leaves the character alone. */
static unsigned unswap(unsigned usage, int swapped)
{
    if (!swapped) return usage;
    return usage == HK_Y ? HK_Z : usage == HK_Z ? HK_Y : usage;
}

/* The PMD key a host key is by position. An ISO keyboard's extra key (left
 * of Z on a PC, left of 1 on a Mac) has no PMD key: it is WRK, like the key
 * left of 1. */
static unsigned positional(unsigned phys)
{
    return phys == HK_NONUS_BACK ? HK_GRAVE : phys;
}

void keyboard_reset(pmd85session *s)
{
    memset(s->host_mods, 0, sizeof s->host_mods);
    memset(s->slots, 0, sizeof s->slots);
    memset(s->key_out, 0, sizeof s->key_out);
    s->ptr_key = 0;
    s->ptr_rst = 0;
    memset(s->ptr_latch, 0, sizeof s->ptr_latch);
}

/* What the keys bound to joystick targets hold, to the joysticks' key
 * source. input_mtx held (joy_mtx nests inside it, never the other way). */
static void push_bound_locked(pmd85session *s)
{
    unsigned bits[PMD85_JOYSTICKS] = { 0, 0 };
    for (size_t i = 0; i < sizeof s->slots / sizeof s->slots[0]; i++) {
        const struct key_slot *k = &s->slots[i];
        if (k->phys && k->target) {
            const int t = k->target - 1;
            bits[PMD85_TARGET_PORT(t)] |= pmd85_action_bit(PMD85_TARGET_ACT(t));
        }
    }
    for (int p = 0; p < PMD85_JOYSTICKS; p++)
        joy_input_set(s, PMD85_SRC_KEYS, p, bits[p]);
}

/* What the slots and the modifiers hold, to the machine as a difference.
 * input_mtx held. */
static void push_locked(pmd85session *s)
{
    uint8_t want[256];
    int force_on = 0, force_off = 0;

    memset(want, 0, sizeof want);
    for (size_t i = 0; i < sizeof s->slots / sizeof s->slots[0]; i++) {
        const struct key_slot *k = &s->slots[i];
        if (!k->phys || k->target) continue;
        want[k->usage] = 1;
        if (k->shift == 1) force_on = 1;
        if (k->shift == 0) force_off = 1;
    }
    for (int i = 0; i < 8; i++) {
        const unsigned u = HK_MOD_FIRST + (unsigned)i;
        if (!s->host_mods[i] || u == HK_LSHIFT || u == HK_RSHIFT) continue;
        if (s->key_mode == PMD85SESSION_KEYS_NATURAL && (u == HK_LALT || u == HK_RALT))
            continue;   /* the layout's third level, not the machine's */
        want[u] = 1;
    }
    if (force_on) {
        want[HK_LSHIFT] = 1;
    } else if (!force_off) {
        want[HK_LSHIFT] = s->host_mods[HK_LSHIFT - HK_MOD_FIRST];
        want[HK_RSHIFT] = s->host_mods[HK_RSHIFT - HK_MOD_FIRST];
    }
    /* the Controllers window's mouse: its key and its latched Shift / STOP */
    if (s->ptr_key) want[s->ptr_key] = 1;
    for (int i = 0; i < 2; i++)
        if (s->ptr_latch[i]) want[s->ptr_latch[i]] = 1;
    /* releases first: a Shift a key forces up goes before that key comes */
    for (int pass = 0; pass < 2; pass++)
        for (int u = 1; u < 256; u++)
            if (want[u] != s->key_out[u] && want[u] == pass) {
                s->key_out[u] = want[u];
                pmd85host_inject_key(want[u], u);
            }
}

static struct key_slot *slot_of(pmd85session *s, unsigned phys)
{
    for (size_t i = 0; i < sizeof s->slots / sizeof s->slots[0]; i++)
        if (s->slots[i].phys == phys) return &s->slots[i];
    return NULL;
}

/* A host key at position phys (1..255) went down or up; unicode is what it
 * typed (0 for nothing), natural whether the Natural mode may use it. */
static void key_common(pmd85session *s, int down, unsigned phys, uint32_t unicode,
                       int natural)
{
    const int swapped = natural ? zy_swapped(s) : 0;
    const int model = s->cur_model;
    const int target = down ? pmd85session_target_for_key(s, phys) : -1;
    struct key_slot *held;
    int bound = 0;     /* a joystick target's key changed */

    pthread_mutex_lock(&s->input_mtx);
    held = slot_of(s, phys);
    if (held && held->target) {
        /* a bound key: its release lets go of what its press held, even
         * after a rebind; a press again is its auto-repeat */
        if (!down) {
            memset(held, 0, sizeof *held);
            bound = 1;
        }
    } else if (down && target >= 0 && !held) {
        struct key_slot *k = slot_of(s, 0);
        if (k) {
            k->phys = (uint8_t)phys;
            k->usage = 0;
            k->shift = -1;
            k->target = (uint8_t)(target + 1);
            bound = 1;
        }
    } else if (phys >= HK_MOD_FIRST && phys < HK_MOD_FIRST + 8) {
        s->host_mods[phys - HK_MOD_FIRST] = down ? 1 : 0;
    } else if (down) {
        if (pmd85host_type_pending())
            pmd85host_type_cancel();   /* a key typed stops a paste */
        if (!held) {                   /* else its auto-repeat: held already */
            struct key_slot *k = slot_of(s, 0);
            if (k) {
                unsigned usage = positional(phys);
                int shift = -1;
                /* Ctrl (the PMD's STOP) or Super/Command: by position */
                const int mods = s->host_mods[HK_LCTRL - HK_MOD_FIRST] ||
                                 s->host_mods[HK_LGUI - HK_MOD_FIRST] ||
                                 s->host_mods[HK_RCTRL - HK_MOD_FIRST] ||
                                 s->host_mods[HK_RGUI - HK_MOD_FIRST];
                unsigned cu;
                int cs;
                if (natural && s->key_mode == PMD85SESSION_KEYS_NATURAL && !mods &&
                    pmd_char_key(model, unicode, &cu, &cs)) {
                    usage = unswap(cu, swapped);
                    shift = cs;
                }
                k->phys = (uint8_t)phys;
                k->usage = (uint8_t)usage;
                k->shift = (int8_t)shift;
                k->target = 0;
            }
        }
    } else if (held) {
        memset(held, 0, sizeof *held);
    }
    push_locked(s);
    if (bound) push_bound_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
}

void pmd85session_key_event(pmd85session *s, int down, unsigned usage,
                            uint32_t keysym, uint32_t unicode)
{
    unsigned phys = usage;
    if (!s) return;
    if (!phys && !pmd85_key_from_event(keysym, unicode, 0, 0, &phys)) return;
    if (phys == 0 || phys > 255) return;
    key_common(s, down, phys, unicode, 1);
}

void pmd85session_key(pmd85session *s, int down, uint32_t keysym,
                      uint32_t unicode, int ctrl_down, int shift_down)
{
    unsigned usage;
    if (!s) return;
    if (!pmd85_key_from_event(keysym, unicode, ctrl_down, shift_down, &usage))
        return;
    if (usage == 0 || usage > 255) return;
    key_common(s, down, usage, 0, 0);
}

void pmd85session_release_all(pmd85session *s)
{
    if (!s) return;
    pthread_mutex_lock(&s->input_mtx);
    keyboard_reset(s);
    push_bound_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
    pmd85host_release_all_keys();
}

/* ---- the Controllers window's keyboard ------------------------------------------- */

/* Shift held: latched by the mouse, or down in the machine's matrix (a host
 * key, a paste). */
static int shift_held_locked(pmd85session *s)
{
    uint8_t cols[16], ssc;
    for (int i = 0; i < 2; i++)
        if (s->ptr_latch[i] == 0xE1 || s->ptr_latch[i] == 0xE5) return 1;
    pmd85host_key_matrix(cols, &ssc);
    return (ssc & 0x20) != 0;        /* Shift's bit, on the Mato too */
}

int pmd85session_keyboard_press(pmd85session *s, int index, int down)
{
    unsigned usage;
    int kind, col, mask, reset = 0;
    if (!s || !controls_keycap(s->cur_model, index, &usage, &kind, &col, &mask))
        return 0;
    if (kind == CONTROLS_CAP_RESET) {
        pthread_mutex_lock(&s->input_mtx);
        if (down) {                      /* RESET only with Shift, as on the machine */
            s->ptr_rst = 1;
            reset = shift_held_locked(s);
        } else if (s->ptr_rst) {
            s->ptr_rst = 0;              /* the latches go with it, as with a key */
            memset(s->ptr_latch, 0, sizeof s->ptr_latch);
            push_locked(s);
        }
        pthread_mutex_unlock(&s->input_mtx);
        return reset;
    }
    if (!usage) return 0;
    usage = unswap(usage, zy_swapped(s));
    pthread_mutex_lock(&s->input_mtx);
    if (kind == CONTROLS_CAP_LATCH) {
        if (down) {                      /* each press toggles it */
            if (s->ptr_latch[0] == usage) s->ptr_latch[0] = 0;
            else if (s->ptr_latch[1] == usage) s->ptr_latch[1] = 0;
            else if (!s->ptr_latch[0]) s->ptr_latch[0] = (uint8_t)usage;
            else if (!s->ptr_latch[1]) s->ptr_latch[1] = (uint8_t)usage;
        }
    } else if (down) {
        if (pmd85host_type_pending())
            pmd85host_type_cancel();
        s->ptr_key = (uint8_t)usage;
    } else if (s->ptr_key == usage) {
        s->ptr_key = 0;                  /* the latches go with the key */
        memset(s->ptr_latch, 0, sizeof s->ptr_latch);
    }
    push_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
    return 0;
}

int pmd85session_keyboard_held(pmd85session *s, int index)
{
    unsigned usage;
    int kind, col, mask, r = 0;
    uint8_t cols[16], ssc;
    if (!s || !controls_keycap(s->cur_model, index, &usage, &kind, &col, &mask))
        return 0;
    if (kind == CONTROLS_CAP_RESET) {
        pthread_mutex_lock(&s->input_mtx);
        r = s->ptr_rst;
        pthread_mutex_unlock(&s->input_mtx);
        return r;
    }
    pmd85host_key_matrix(cols, &ssc);
    if (mask && ((col == 16 && (ssc & mask)) || (col < 16 && (cols[col] & mask))))
        r |= 1;
    if (kind == CONTROLS_CAP_LATCH && usage) {
        pthread_mutex_lock(&s->input_mtx);
        if (s->ptr_latch[0] == usage || s->ptr_latch[1] == usage) r |= 2;
        pthread_mutex_unlock(&s->input_mtx);
    }
    return r;
}

void pmd85session_keyboard_release(pmd85session *s)
{
    if (!s) return;
    pthread_mutex_lock(&s->input_mtx);
    s->ptr_key = 0;
    s->ptr_rst = 0;
    memset(s->ptr_latch, 0, sizeof s->ptr_latch);
    push_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
}

void pmd85session_set_key_mode(pmd85session *s, int mode)
{
    if (!s) return;
    mode = mode == PMD85SESSION_KEYS_NATURAL ? PMD85SESSION_KEYS_NATURAL
                                             : PMD85SESSION_KEYS_POSITIONAL;
    pmd85session_set_int(s, "key_mode", mode);
    pmd85session_release_all(s);
    pthread_mutex_lock(&s->input_mtx);
    s->key_mode = mode;
    pthread_mutex_unlock(&s->input_mtx);
}

int pmd85session_key_mode(pmd85session *s)
{
    return s ? s->key_mode : PMD85SESSION_KEYS_POSITIONAL;
}

/* ---- paste ---------------------------------------------------------------- */

int keyboard_paste_taps(int model, int exchange_zy, const char *utf8,
                        pmd85host_tap *out, int max)
{
    int n = 0;
    if (!utf8) return 0;
    for (const unsigned char *p = (const unsigned char *)utf8; *p && n < max; p++) {
        uint32_t ch = *p;
        unsigned usage;
        int shift;
        pmd85host_tap t;

        if (ch >= 0x80) {
            /* beyond ASCII: no PMD key; skip the whole sequence */
            while ((p[1] & 0xC0) == 0x80) p++;
            continue;
        }
        if (ch == '\r') {
            if (p[1] == '\n') continue;   /* CR LF is one line end */
            ch = '\n';
        }
        if (ch == '\t') ch = ' ';
        memset(&t, 0, sizeof t);
        t.hold = TAP_HOLD;
        t.gap = GAP_KEY;
        if (ch == '\n') {
            t.keys[1] = HK_RETURN;
            t.gap = GAP_LINE;
        } else if (pmd_char_key(model, ch, &usage, &shift)) {
            t.keys[0] = shift ? HK_LSHIFT : 0;
            t.keys[1] = (uint8_t)unswap(usage, exchange_zy);
        } else {
            continue;
        }
        /* the same key again: the scan must see it let go in between */
        if (n > 0 && out[n - 1].keys[1] == t.keys[1] && out[n - 1].gap < GAP_SAME)
            out[n - 1].gap = GAP_SAME;
        out[n++] = t;
    }
    return n;
}

int pmd85session_paste(pmd85session *s, const char *utf8)
{
    pmd85host_tap *taps;
    int n, queued;
    size_t len;

    if (!s || !s->running || !utf8) return 0;
    len = strlen(utf8);
    taps = malloc((len + 1) * sizeof *taps);
    if (!taps) return 0;
    n = keyboard_paste_taps(s->cur_model, zy_swapped(s), utf8, taps, (int)len + 1);
    queued = pmd85host_type(taps, n);
    free(taps);
    return queued;
}

int pmd85session_paste_pending(pmd85session *s)
{
    return (s && s->running) ? pmd85host_type_pending() : 0;
}

void pmd85session_paste_cancel(pmd85session *s)
{
    if (s) pmd85host_type_cancel();
}
