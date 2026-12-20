/*
 * bindings -- the Controllers window's remappable table (pmd85controls.h):
 * for each joystick target one host key (its HID usage) and one gamepad
 * button; rebinding steals. Persisted as one "bindings" setting holding only
 * what differs from the defaults ("4.k:44 9.b:2": target 4's key is usage
 * 0x2C, target 9's button is West).
 *
 * After fujinet-go-atari800-desktop's core/src/bindings.c (Thomas
 * Cherryhomes), cut down to the PMD's ten targets, keyed by the HID usage
 * the PMD app's keyboard already works in, and kept in the session rather
 * than process-wide.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "session_internal.h"

/* ---- defaults --------------------------------------------------------------- */

static void defaults(pmd85_binding *t)
{
    for (int i = 0; i < PMD85_TARGET_COUNT; i++) {
        t[i].usage = 0;
        t[i].button = PMD85_PAD_BTN_NONE;
    }
    /* no keys: the whole keyboard is the PMD's; South fires on both */
    for (int p = 0; p < PMD85_JOYSTICKS; p++)
        t[PMD85_TARGET_JOY(p, PMD85_ACT_FIRE)].button = PMD85_PAD_BTN_SOUTH;
}

int pmd85session_key_bindable(uint32_t usage)
{
    /* Alt and Super/Command: the frontends' hotkeys (the PMD's matrix
     * ignores keys while they are held, too) */
    return usage > 0 && usage < 256 && usage != 0xE2 && usage != 0xE3 &&
           usage != 0xE6 && usage != 0xE7;
}

static int valid_button(int b)
{
    return (b >= 0 && b < PMD85_PAD_BTN_COUNT) ||
           (b >= PMD85_PAD_BTN_RAW_BASE && b <= PMD85_PAD_BTN_RAW_LAST);
}

/* ---- persistence -------------------------------------------------------------- */

static void persist_locked(pmd85session *s)
{
    pmd85_binding def[PMD85_TARGET_COUNT];
    char out[1024];
    size_t len = 0;
    defaults(def);
    out[0] = '\0';
    for (int t = 0; t < PMD85_TARGET_COUNT && len < sizeof out; t++) {
        if (s->bind[t].usage != def[t].usage)
            len += (size_t)snprintf(out + len, sizeof out - len, "%s%d.k:%u",
                                    len ? " " : "", t, (unsigned)s->bind[t].usage);
        if (len < sizeof out && s->bind[t].button != def[t].button)
            len += (size_t)snprintf(out + len, sizeof out - len, "%s%d.b:%d",
                                    len ? " " : "", t, s->bind[t].button);
    }
    pmd85session_set_str(s, "bindings", out);
}

void bindings_init(pmd85session *s)
{
    const char *p;
    char packed[1024];
    pthread_mutex_lock(&s->bind_mtx);
    defaults(s->bind);
    snprintf(packed, sizeof packed, "%s", pmd85session_get_str(s, "bindings", ""));
    for (p = packed; *p;) {
        int target = -1;
        char kind = 0;
        long value = 0;
        const char *end = strchr(p, ' ');
        if (sscanf(p, "%d.%c:%ld", &target, &kind, &value) == 3 &&
            target >= 0 && target < PMD85_TARGET_COUNT) {
            if (kind == 'k')
                s->bind[target].usage =
                    pmd85session_key_bindable((uint32_t)value) ? (uint32_t)value : 0;
            else if (kind == 'b')
                s->bind[target].button =
                    valid_button((int)value) ? (int)value : PMD85_PAD_BTN_NONE;
        }
        if (!end) break;
        p = end + 1;
    }
    pthread_mutex_unlock(&s->bind_mtx);
}

/* ---- lookups --------------------------------------------------------------------- */

int pmd85session_target_for_key(pmd85session *s, uint32_t usage)
{
    int found = -1;
    if (!s || !usage) return -1;
    pthread_mutex_lock(&s->bind_mtx);
    for (int t = 0; t < PMD85_TARGET_COUNT && found < 0; t++)
        if (s->bind[t].usage == usage) found = t;
    pthread_mutex_unlock(&s->bind_mtx);
    return found;
}

/* A button means something on its pad's own joystick only. */
int pmd85session_target_for_button(pmd85session *s, int port, int button)
{
    int found = -1;
    if (!s || button == PMD85_PAD_BTN_NONE || port < 0 || port >= PMD85_JOYSTICKS)
        return -1;
    pthread_mutex_lock(&s->bind_mtx);
    for (int a = 0; a < PMD85_ACT_PER_PORT && found < 0; a++)
        if (s->bind[PMD85_TARGET_JOY(port, a)].button == button)
            found = PMD85_TARGET_JOY(port, a);
    pthread_mutex_unlock(&s->bind_mtx);
    return found;
}

pmd85_binding pmd85session_binding_get(pmd85session *s, int target)
{
    pmd85_binding b = { 0, PMD85_PAD_BTN_NONE };
    if (!s || target < 0 || target >= PMD85_TARGET_COUNT) return b;
    pthread_mutex_lock(&s->bind_mtx);
    b = s->bind[target];
    pthread_mutex_unlock(&s->bind_mtx);
    return b;
}

static void describe(const int *victims, int n, char *stolen, int stolensz)
{
    int len = 0;
    if (!stolen || stolensz <= 0) return;
    stolen[0] = '\0';
    for (int i = 0; i < n && len < stolensz; i++)
        len += snprintf(stolen + len, (size_t)(stolensz - len), "%s%s", i ? ", " : "",
                        pmd85_target_name(victims[i]));
}

void pmd85session_binding_set_key(pmd85session *s, int target, uint32_t usage,
                                  char *stolen, int stolensz)
{
    int victims[PMD85_TARGET_COUNT], n = 0;
    if (stolen && stolensz > 0) stolen[0] = '\0';
    if (!s || target < 0 || target >= PMD85_TARGET_COUNT) return;
    if (usage && !pmd85session_key_bindable(usage)) return;
    pthread_mutex_lock(&s->bind_mtx);
    if (usage)
        for (int t = 0; t < PMD85_TARGET_COUNT; t++)
            if (t != target && s->bind[t].usage == usage) {
                s->bind[t].usage = 0;
                victims[n++] = t;
            }
    s->bind[target].usage = usage;
    persist_locked(s);
    pthread_mutex_unlock(&s->bind_mtx);
    describe(victims, n, stolen, stolensz);
}

void pmd85session_binding_set_button(pmd85session *s, int target, int button,
                                     char *stolen, int stolensz)
{
    int victims[PMD85_TARGET_COUNT], n = 0;
    const int port = PMD85_TARGET_PORT(target);
    if (stolen && stolensz > 0) stolen[0] = '\0';
    if (!s || target < 0 || target >= PMD85_TARGET_COUNT) return;
    if (button != PMD85_PAD_BTN_NONE && !valid_button(button)) return;
    pthread_mutex_lock(&s->bind_mtx);
    if (button != PMD85_PAD_BTN_NONE)
        for (int a = 0; a < PMD85_ACT_PER_PORT; a++) {
            const int t = PMD85_TARGET_JOY(port, a);
            if (t != target && s->bind[t].button == button) {
                s->bind[t].button = PMD85_PAD_BTN_NONE;
                victims[n++] = t;
            }
        }
    s->bind[target].button = button;
    persist_locked(s);
    pthread_mutex_unlock(&s->bind_mtx);
    describe(victims, n, stolen, stolensz);
}

void pmd85session_binding_clear(pmd85session *s, int target)
{
    if (!s || target < 0 || target >= PMD85_TARGET_COUNT) return;
    pthread_mutex_lock(&s->bind_mtx);
    s->bind[target].usage = 0;
    s->bind[target].button = PMD85_PAD_BTN_NONE;
    persist_locked(s);
    pthread_mutex_unlock(&s->bind_mtx);
}

void pmd85session_bindings_reset(pmd85session *s)
{
    if (!s) return;
    pthread_mutex_lock(&s->bind_mtx);
    defaults(s->bind);
    pmd85session_set_str(s, "bindings", "");
    pthread_mutex_unlock(&s->bind_mtx);
}

/* ---- names ------------------------------------------------------------------------- */

static const char *const k_pad_names[PMD85_PAD_BTN_COUNT] = {
    "South", "East", "West", "North", "Back", "Guide", "Start", "Left Stick",
    "Right Stick", "Left Shoulder", "Right Shoulder", "D-pad Up", "D-pad Down",
    "D-pad Left", "D-pad Right", "Left Trigger", "Right Trigger",
};

const char *pmd85_pad_button_name(int button)
{
    static char buf[24];
    if (button >= 0 && button < PMD85_PAD_BTN_COUNT) return k_pad_names[button];
    if (button >= PMD85_PAD_BTN_RAW_BASE && button <= PMD85_PAD_BTN_RAW_LAST) {
        snprintf(buf, sizeof buf, "Button %d", button - PMD85_PAD_BTN_RAW_BASE);
        return buf;
    }
    return "";
}

int pmd85session_binding_label(pmd85session *s, int target, char *dst, int dstsz)
{
    const pmd85_binding b = pmd85session_binding_get(s, target);
    char key[32];
    const char *pad = pmd85_pad_button_name(b.button);
    if (!dst || dstsz <= 0) return 0;
    pmd85session_key_name(b.usage, key, sizeof key);
    if (key[0] && pad[0]) return snprintf(dst, (size_t)dstsz, "%s \xc2\xb7 %s", key, pad);
    return snprintf(dst, (size_t)dstsz, "%s", key[0] ? key : pad);
}
