/*
 * The keyboard: native key codes to positions (hid_keys.c), the Positional
 * and Natural key modes (what reaches the machine, as the host's key queue
 * sees it), paste's taps, and the host playing them frame by frame.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>

#include "pmd85_host.h"
#include "pmd85session.h"
#include "session_internal.h"
#include "test_util.h"

static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "FAIL: " __VA_ARGS__); \
    fprintf(stderr, "\n"); failures++; } } while (0)

/* ---- what reached the machine ----
 * In one event's push, releases go first, then presses, each in usage
 * order; all land in the same frame. */

static char got[1024];

static void sink(int down, int usage)
{
    char e[16];
    snprintf(e, sizeof e, "%s%02X ", down ? "+" : "-", usage);
    strncat(got, e, sizeof got - strlen(got) - 1);
}

/* the queue drained (twice: a release held back for a frame comes next) */
static const char *drained(void)
{
    got[0] = 0;
    pmd85host_drain_keys(sink);
    pmd85host_drain_keys(sink);
    if (got[0]) got[strlen(got) - 1] = 0;
    return got;
}

static void expect(const char *what, const char *want)
{
    const char *g = drained();
    CHECK(!strcmp(g, want), "%s: \"%s\", want \"%s\"", what, g, want);
}

#define KEY(down, usage, uni) pmd85session_key_event(s, down, usage, 0, uni)

static void hid_tables(void)
{
    /* GTK: evdev KEY_A 30, KEY_SEMICOLON 39, KEY_APOSTROPHE 40, KEY_102ND 86 */
    CHECK(pmd85session_hid_from_evdev(30) == 0x04, "evdev A");
    CHECK(pmd85session_hid_from_evdev(39) == 0x33, "evdev ;");
    CHECK(pmd85session_hid_from_evdev(40) == 0x34, "evdev '");
    CHECK(pmd85session_hid_from_evdev(41) == 0x35, "evdev `");
    CHECK(pmd85session_hid_from_evdev(86) == 0x64, "evdev 102nd (ISO)");
    CHECK(pmd85session_hid_from_evdev(42) == 0xE1, "evdev Left Shift");
    CHECK(pmd85session_hid_from_evdev(100) == 0xE6, "evdev Right Alt");
    CHECK(pmd85session_hid_from_evdev(96) == 0x58, "evdev KP Enter");
    CHECK(pmd85session_hid_from_evdev(999) == 0, "evdev past the table");
    /* macOS: kVK_ANSI_A 0x00, Quote 0x27, Semicolon 0x29, Grave 0x32,
     * ISO_Section 0x0A, digits 0x12.. (5 at 0x17, 6 at 0x16) */
    CHECK(pmd85session_hid_from_macos_keycode(0x00) == 0x04, "macOS A");
    CHECK(pmd85session_hid_from_macos_keycode(0x27) == 0x34, "macOS '");
    CHECK(pmd85session_hid_from_macos_keycode(0x29) == 0x33, "macOS ;");
    CHECK(pmd85session_hid_from_macos_keycode(0x32) == 0x35, "macOS `");
    CHECK(pmd85session_hid_from_macos_keycode(0x0A) == 0x64, "macOS ISO section");
    CHECK(pmd85session_hid_from_macos_keycode(0x12) == 0x1E, "macOS 1");
    CHECK(pmd85session_hid_from_macos_keycode(0x17) == 0x22, "macOS 5");
    CHECK(pmd85session_hid_from_macos_keycode(0x16) == 0x23, "macOS 6");
    CHECK(pmd85session_hid_from_macos_keycode(0x38) == 0xE1, "macOS Shift");
    CHECK(pmd85session_hid_from_macos_keycode(0x3D) == 0xE6, "macOS Right Option");
    /* Windows: scan 1E A, E0 1C Keypad Enter */
    CHECK(pmd85session_hid_from_win_scancode(0x1E, 0) == 0x04, "win A");
    CHECK(pmd85session_hid_from_win_scancode(0x1C, 1) == 0x58, "win E0 1C");
}

static void positional(pmd85session *s)
{
    pmd85session_set_key_mode(s, PMD85SESSION_KEYS_POSITIONAL);
    drained();
    KEY(1, 0xE1, 0);
    KEY(1, 0x33, ':');                 /* US Shift+; : by position, the ; key */
    expect("Shift+; down", "+E1 +33");
    KEY(0, 0x33, 0);
    KEY(0, 0xE1, 0);
    expect("Shift+; up", "-33 -E1");
    KEY(1, 0x64, '\\');                /* an ISO keyboard's extra key: WRK */
    KEY(0, 0x64, 0);
    expect("ISO key", "+35 -35");
    KEY(1, 0xE6, 0);                   /* Alt reaches the machine here */
    KEY(0, 0xE6, 0);
    expect("Right Alt", "+E6 -E6");
    /* the keysym path, for a key with no position */
    pmd85session_key_event(s, 1, 0, 0xFF0D, 0);
    pmd85session_key_event(s, 0, 0, 0xFF0D, 0);
    expect("Return by keysym", "+28 -28");
}

static void natural(pmd85session *s)
{
    pmd85session_set_int(s, "exchange_zy", 1);
    pmd85session_set_key_mode(s, PMD85SESSION_KEYS_NATURAL);
    drained();

    /* US ":" is Shift+;, the PMD's ":" key is unshifted: Shift goes up */
    KEY(1, 0xE1, 0);
    expect("Shift", "+E1");
    KEY(1, 0x33, ':');
    expect(": down", "-E1 +34");
    KEY(0, 0x33, 0);
    expect(": up, Shift back", "-34 +E1");
    /* US '"' is Shift+', the PMD's is Shift+2: Shift stays */
    KEY(1, 0x34, '"');
    expect("\" down", "+1F");
    KEY(0, 0x34, 0);
    KEY(0, 0xE1, 0);
    expect("\" and Shift up", "-1F -E1");

    /* "a" on a 2A is Shift+A (capitals unshifted) */
    KEY(1, 0x04, 'a');
    expect("a down", "+04 +E1");
    KEY(0, 0x04, 'a');
    expect("a up", "-04 -E1");

    /* Czech AltGr+V is "@": Alt kept from the machine, the @ key unshifted */
    KEY(1, 0xE6, 0);
    KEY(1, 0x19, '@');
    expect("AltGr+V = @", "+2F");
    KEY(0, 0x19, 0);
    KEY(0, 0xE6, 0);
    expect("@ up", "-2F");

    /* "Z" with the Z/Y swap on: the PMD's Z key, pressed through the swap */
    KEY(1, 0xE1, 0);
    expect("Shift", "+E1");
    KEY(1, 0x1D, 'Z');
    expect("Z down", "-E1 +1D");
    KEY(0, 0x1D, 'Z');
    expect("Z up", "-1D +E1");
    KEY(0, 0xE1, 0);
    expect("Shift up", "-E1");

    /* Ctrl (STOP) held: by position */
    KEY(1, 0xE0, 0);
    KEY(1, 0x06, 'c');
    expect("Ctrl+C", "+E0 +06");
    KEY(0, 0x06, 0);
    KEY(0, 0xE0, 0);
    expect("Ctrl+C up", "-06 -E0");

    /* a dead key (no character): by position; Czech "ě" on the 2 key too */
    KEY(1, 0x34, 0);
    KEY(1, 0x1F, 0x11B);
    expect("dead key, ě", "+34 +1F");
    /* the release lets go of what the press held, whatever it says */
    KEY(0, 0x34, '\'');
    KEY(0, 0x1F, '2');
    expect("their releases", "-34 -1F");

    /* auto-repeat: held already, nothing new */
    KEY(1, 0x1E, '1');
    KEY(1, 0x1E, '1');
    KEY(0, 0x1E, 0);
    expect("repeat", "+1E -1E");

    /* the 85-1 has no lower case: "a" is A, unshifted */
    pmd85session_set_model(s, PMD85SESSION_MODEL_1);
    KEY(1, 0x04, 'a');
    KEY(0, 0x04, 0);
    expect("85-1 a", "+04 -04");
    pmd85session_set_model(s, PMD85SESSION_MODEL_2A);

    pmd85session_set_key_mode(s, PMD85SESSION_KEYS_POSITIONAL);
    drained();
}

static void taps(void)
{
    pmd85host_tap t[16];
    /* A b CRLF tab z é !! on a 2A with the swap: é has no key */
    int n = keyboard_paste_taps(PMD85SESSION_MODEL_2A, 1, "Ab\r\n\tz\xc3\xa9!!", t, 16);
    static const uint8_t want[][3] = {   /* shift, key, gap */
        { 0, 0x04, 3 }, { 0xE1, 0x05, 3 }, { 0, 0x28, 25 }, { 0, 0x2C, 3 },
        { 0xE1, 0x1D, 3 }, { 0xE1, 0x1E, 6 }, { 0xE1, 0x1E, 3 },
    };
    CHECK(n == 7, "taps: %d, want 7", n);
    for (int i = 0; i < n && i < 7; i++)
        CHECK(t[i].keys[0] == want[i][0] && t[i].keys[1] == want[i][1] && t[i].gap == want[i][2] &&
              t[i].hold == 3, "tap %d: %02X %02X gap %d, want %02X %02X gap %d", i,
              t[i].keys[0], t[i].keys[1], t[i].gap, want[i][0], want[i][1], want[i][2]);
    /* a lone CR is a line end too; the swap off leaves Z on its key */
    n = keyboard_paste_taps(PMD85SESSION_MODEL_2A, 0, "\rZ", t, 16);
    CHECK(n == 2 && t[0].keys[1] == 0x28 && t[1].keys[1] == 0x1C, "CR, Z unswapped");
    /* the 85-1 types capitals for lower case, and has no { */
    n = keyboard_paste_taps(PMD85SESSION_MODEL_1, 0, "a{", t, 16);
    CHECK(n == 1 && t[0].keys[0] == 0 && t[0].keys[1] == 0x04, "85-1 a{");
}

static void playing(void)
{
    /* two taps, the same key: down 3 frames, up 6, down 3 */
    pmd85host_tap t[2] = { { { 0xE1, 0x1E }, 3, 6 }, { { 0, 0x1E }, 3, 3 } };
    char log[256] = "";
    drained();
    CHECK(pmd85host_type(t, 2) == 2, "type");
    for (int f = 0; f < 16; f++) {
        char e[64];
        pmd85host_type_service();
        snprintf(e, sizeof e, "%d:%s|", f, drained());
        if (strcmp(e + (e[1] == ':' ? 2 : 3), "|")) strncat(log, e, sizeof log - strlen(log) - 1);
    }
    CHECK(!strcmp(log, "0:+E1 +1E|3:-E1 -1E|9:+1E|12:-1E|"), "played: %s", log);
    CHECK(pmd85host_type_pending() == 0, "pending after");
    /* cancel lets go of the tap held */
    CHECK(pmd85host_type(t, 2) == 2, "type again");
    pmd85host_type_service();
    drained();
    pmd85host_type_cancel();
    CHECK(!strcmp(drained(), "-E1 -1E"), "cancel: %s", got);
    CHECK(pmd85host_type_pending() == 0, "pending after cancel");
}

int main(void)
{
    char dir[1024], cfg[1100], data[1100];
    pmd85session_paths paths;
    pmd85session *s;

    hid_tables();
    taps();
    playing();

    if (test_mkdtemp(dir, sizeof dir, "pmd85-keyboard") != 0) return 77;
    snprintf(cfg, sizeof cfg, "%s/config", dir);
    snprintf(data, sizeof data, "%s/data", dir);
    memset(&paths, 0, sizeof paths);
    paths.config_dir = cfg;
    paths.data_dir = data;
    paths.fujinet_lib = "";
    s = pmd85session_new(&paths);
    CHECK(s != NULL, "pmd85session_new");
    if (s) {
        pmd85session_set_model(s, PMD85SESSION_MODEL_2A);
        positional(s);
        natural(s);
        pmd85session_free(s);
    }
    test_rmtree(dir);

    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("keyboard: ok\n");
    return 0;
}
