/*
 * The Controllers window's core (pmd85controls.h): the stick from a drag,
 * what a click lands on, the display list, the keycaps, the bindings (with
 * their persistence), bound keys driving the joysticks instead of the PMD,
 * the window's keyboard, and the held state read back from a running
 * machine's matrix.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pmd85_host.h"
#include "pmd85session.h"
#include "roms_embedded.h"
#include "session_internal.h"
#include "test_util.h"

static int failures;

#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "FAIL: " __VA_ARGS__); \
    fprintf(stderr, "\n"); failures++; } } while (0)

static char got[1024];

static void sink(int down, int usage)
{
    char e[16];
    snprintf(e, sizeof e, "%s%02X ", down ? "+" : "-", usage);
    strncat(got, e, sizeof got - strlen(got) - 1);
}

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

static int cap(int model, const char *label)
{
    for (int i = 0; i < pmd85_keycap_count(model); i++) {
        const char *l, *sh;
        pmd85_keycap_info(model, i, &l, &sh);
        if (!strcmp(l, label)) return i;
    }
    return -1;
}

static void sticks(void)
{
    const unsigned U = PMD85SESSION_JOY_UP, D = PMD85SESSION_JOY_DOWN;
    const unsigned L = PMD85SESSION_JOY_LEFT, R = PMD85SESSION_JOY_RIGHT;
    CHECK(pmd85_stick_from_vector(0, 0, 20) == 0, "centre");
    CHECK(pmd85_stick_from_vector(3, 0, 20) == 0, "inside the dead fifth");
    CHECK(pmd85_stick_from_vector(10, 0, 20) == R, "right");
    CHECK(pmd85_stick_from_vector(-10, 0, 20) == L, "left");
    CHECK(pmd85_stick_from_vector(0, -10, 20) == U, "up (screen y up)");
    CHECK(pmd85_stick_from_vector(0, 10, 20) == D, "down");
    CHECK(pmd85_stick_from_vector(8, -8, 20) == (U | R), "up-right");
    CHECK(pmd85_stick_from_vector(-8, 8, 20) == (D | L), "down-left");
    CHECK(pmd85_stick_from_vector(10, -3, 20) == R, "mostly right");
    CHECK(pmd85_stick_target(1, 0, -10, 20) == PMD85_TARGET_JOY(1, PMD85_ACT_UP), "target up");
    CHECK(pmd85_stick_target(0, -10, 2, 20) == PMD85_TARGET_JOY(0, PMD85_ACT_LEFT), "target left");
    CHECK(pmd85_stick_target(0, 1, 1, 20) == -1, "target centre");
    CHECK(pmd85_action_bit(PMD85_ACT_FIRE) == PMD85SESSION_JOY_FIRE, "fire bit");
    CHECK(!strcmp(pmd85_target_name(PMD85_TARGET_JOY(1, PMD85_ACT_RIGHT)), "Joystick 2: Right"),
          "target name");
}

static void hits(void)
{
    pmd85_hit h;
    float w, hgt;
    int i;

    pmd85_controls_size(PMD85_SCENE_JOYSTICKS, 0, &w, &hgt);
    CHECK(w > 150 && hgt > 120, "joysticks scene %.0f x %.0f", w, hgt);

    /* find each K20's dome by scanning the middle band: the stick part */
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        int found = 0;
        for (float x = 0; x < w && !found; x += 0.5f)
            for (float y = 0; y < hgt && !found; y += 0.5f)
                if (pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, 0, x, y, &h) == PMD85_HIT_STICK &&
                    h.port == p) {
                    found = 1;
                    CHECK(h.r > 15 && h.r < 40, "stick reach %.1f", h.r);
                    /* the dome's centre is a stick hit too, and a drag from
                     * it steers nowhere */
                    CHECK(pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, 0, h.cx, h.cy, &h) ==
                          PMD85_HIT_STICK && h.port == p, "dome centre");
                }
        CHECK(found, "K20 %d has a stick", p + 1);
    }
    /* the button is on the top edge, wider to click than it looks: just
     * above the case, and well inside it, both fire */
    CHECK(pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, 0, 6.0f + 25.0f, 15.0f - 2.0f, &h) ==
          PMD85_HIT_FIRE && h.port == 0, "fire on the button");
    CHECK(pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, 0, 6.0f + 30.0f, 15.0f + 18.0f, &h) ==
          PMD85_HIT_FIRE && h.port == 0, "fire inside the front of the case");
    CHECK(pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, 0, 6.0f + 66.0f, 15.0f + 100.0f, &h) ==
          PMD85_HIT_BODY, "the case's corner is the body");
    CHECK(pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, 0, 6.0f + 70.0f + 17.0f, 60.0f, &h) ==
          PMD85_HIT_NONE, "between the K20s");

    /* keys: every cap is hit at its own centre, on the 2A all of them */
    pmd85_controls_size(PMD85_SCENE_KEYBOARD, PMD85SESSION_MODEL_2A, &w, &hgt);
    for (i = 0; i < pmd85_keycap_count(PMD85SESSION_MODEL_2A); i++) {
        int k = 0, hit = 0;
        for (float x = 0; x < w && !hit; x += 1.0f)
            for (float y = 0; y < hgt && !hit; y += 1.0f) {
                k = pmd85_controls_hit(PMD85_SCENE_KEYBOARD, PMD85SESSION_MODEL_2A, x, y, &h);
                if ((k == PMD85_HIT_KEY || k == PMD85_HIT_RESET) && h.key == i) hit = 1;
            }
        CHECK(hit, "cap %d reachable", i);
    }
    i = cap(PMD85SESSION_MODEL_2A, "RST");
    CHECK(i >= 0, "an RST cap");
    {
        const char *l, *sh;
        CHECK(pmd85_keycap_info(PMD85SESSION_MODEL_2A, cap(PMD85SESSION_MODEL_2A, "1"), &l, &sh) &&
              sh && !strcmp(sh, "!"), "! over 1");
        CHECK(pmd85_keycap_info(PMD85SESSION_MODEL_2A, cap(PMD85SESSION_MODEL_2A, "@"), &l, &sh) &&
              sh && !strcmp(sh, "`"), "` over @");
        CHECK(cap(PMD85SESSION_MODEL_1, "}") >= 0, "{ } on every model, the 85-1 too");
        /* the Mato has no K keys: dimmed, not hit */
        CHECK(!pmd85_keycap_info(PMD85SESSION_MODEL_MATO, cap(PMD85SESSION_MODEL_MATO, "K0"), &l, &sh),
              "no K0 on the Mato");
        CHECK(pmd85_keycap_info(PMD85SESSION_MODEL_MATO, cap(PMD85SESSION_MODEL_MATO, "EOL"), &l, &sh),
              "EOL on the Mato");
        for (int m = PMD85SESSION_MODEL_1; m <= PMD85SESSION_MODEL_C2717; m++)
            if (m != PMD85SESSION_MODEL_MATO)
                for (int c = 0; c < pmd85_keycap_count(m); c++)
                    CHECK(pmd85_keycap_info(m, c, &l, &sh), "model %d cap %d present", m, c);
    }
}

static void art(void)
{
    static pmd85_art out[PMD85_ART_MAX];
    pmd85_controls_state st;
    pmd85_controls_view v;
    float w, h;
    memset(&st, 0, sizeof st);
    memset(&v, 0, sizeof v);
    st.model = PMD85SESSION_MODEL_2A;
    st.running = 1;
    st.joysticks = 3;
    st.joystick_interface = 1;
    st.held[0] = PMD85SESSION_JOY_UP | PMD85SESSION_JOY_FIRE;
    st.leds = 3;
    memset(st.keys, 1, sizeof st.keys);
    v.show_bindings = 1;
    v.map = 2;
    v.map_target = PMD85_TARGET_JOY(1, PMD85_ACT_FIRE);
    for (int scene = 0; scene < 2; scene++) {
        int n = pmd85_controls_art(scene, &st, &v, out, PMD85_ART_MAX);
        int texts = 0;
        pmd85_controls_size(scene, st.model, &w, &h);
        CHECK(n > 50 && n < PMD85_ART_MAX, "scene %d: %d ops", scene, n);
        for (int i = 0; i < n; i++) {
            const pmd85_art *a = &out[i];
            CHECK(a->op <= PMD85_ART_TEXT, "op %d kind", i);
            CHECK(a->npts <= PMD85_ART_MAX_PTS, "op %d points", i);
            if (a->op == PMD85_ART_TEXT) {
                texts++;
                CHECK(a->text[0] && a->h > 0, "op %d text", i);
            }
            if (a->op == PMD85_ART_RECT)
                CHECK(a->x > -20 && a->y > -20 && a->x + a->w < w + 20 && a->y + a->h < h + 20,
                      "scene %d op %d inside", scene, i);
        }
        CHECK(texts > 5, "scene %d has text", scene);
        /* a too small buffer is never overrun */
        CHECK(pmd85_controls_art(scene, &st, &v, out, 10) == 10, "scene %d capped", scene);
    }
    st.joysticks = 0;
    st.joystick_interface = 0;
    CHECK(pmd85_controls_art(PMD85_SCENE_JOYSTICKS, &st, NULL, out, PMD85_ART_MAX) > 50,
          "dimmed joysticks");
}

static void bindings(pmd85session *s)
{
    char stolen[128], label[48];
    pmd85_binding b;
    const int up1 = PMD85_TARGET_JOY(0, PMD85_ACT_UP), fire1 = PMD85_TARGET_JOY(0, PMD85_ACT_FIRE);
    const int down1 = PMD85_TARGET_JOY(0, PMD85_ACT_DOWN), fire2 = PMD85_TARGET_JOY(1, PMD85_ACT_FIRE);

    b = pmd85session_binding_get(s, fire1);
    CHECK(b.usage == 0 && b.button == PMD85_PAD_BTN_SOUTH, "default fire: South, no key");
    b = pmd85session_binding_get(s, up1);
    CHECK(b.usage == 0 && b.button == PMD85_PAD_BTN_NONE, "default up: nothing");
    CHECK(pmd85session_target_for_key(s, 0x1A) == -1, "no keys bound by default");

    CHECK(!pmd85session_key_bindable(0xE2) && !pmd85session_key_bindable(0xE7) &&
          pmd85session_key_bindable(0xE4), "Alt and GUI never, Right Ctrl yes");
    pmd85session_binding_set_key(s, up1, 0xE2, stolen, sizeof stolen);
    CHECK(pmd85session_binding_get(s, up1).usage == 0, "Alt refused");

    pmd85session_binding_set_key(s, up1, 0x1A, stolen, sizeof stolen);          /* W */
    CHECK(pmd85session_target_for_key(s, 0x1A) == up1 && !stolen[0], "W is Up");
    pmd85session_binding_set_key(s, down1, 0x1A, stolen, sizeof stolen);
    CHECK(pmd85session_target_for_key(s, 0x1A) == down1, "W moved to Down");
    CHECK(!strcmp(stolen, "Joystick 1: Up"), "stolen from Up: \"%s\"", stolen);
    CHECK(pmd85session_binding_get(s, up1).usage == 0, "Up lost W");

    /* a button steals only on its own joystick */
    pmd85session_binding_set_button(s, up1, PMD85_PAD_BTN_SOUTH, stolen, sizeof stolen);
    CHECK(pmd85session_binding_get(s, fire1).button == PMD85_PAD_BTN_NONE, "fire 1 lost South");
    CHECK(pmd85session_binding_get(s, fire2).button == PMD85_PAD_BTN_SOUTH, "fire 2 kept it");
    CHECK(pmd85session_target_for_button(s, 0, PMD85_PAD_BTN_SOUTH) == up1, "South is up on 1");
    CHECK(pmd85session_target_for_button(s, 1, PMD85_PAD_BTN_SOUTH) == fire2, "and fire on 2");

    pmd85session_binding_set_key(s, fire1, 0x2C, stolen, sizeof stolen);        /* Space */
    pmd85session_binding_set_button(s, fire1, PMD85_PAD_BTN_RAW_BASE + 3, stolen, sizeof stolen);
    pmd85session_binding_label(s, fire1, label, sizeof label);
    CHECK(!strcmp(label, "Space \xc2\xb7 Button 3"), "label \"%s\"", label);
    pmd85session_binding_label(s, down1, label, sizeof label);
    CHECK(!strcmp(label, "W"), "label \"%s\"", label);
    pmd85session_binding_clear(s, fire1);
    b = pmd85session_binding_get(s, fire1);
    CHECK(b.usage == 0 && b.button == PMD85_PAD_BTN_NONE, "cleared");
    CHECK(strstr(pmd85session_get_str(s, "bindings", ""), "1.k:26") != NULL,
          "persisted: \"%s\"", pmd85session_get_str(s, "bindings", ""));
}

static void reloaded(pmd85session *s)
{
    /* what bindings() left, read back by a new session */
    const int down1 = PMD85_TARGET_JOY(0, PMD85_ACT_DOWN), up1 = PMD85_TARGET_JOY(0, PMD85_ACT_UP);
    CHECK(pmd85session_target_for_key(s, 0x1A) == down1, "reloaded: W is Down");
    CHECK(pmd85session_target_for_button(s, 0, PMD85_PAD_BTN_SOUTH) == up1, "reloaded: South");
    pmd85session_bindings_reset(s);
    CHECK(pmd85session_target_for_key(s, 0x1A) == -1, "reset: no keys");
    CHECK(pmd85session_binding_get(s, PMD85_TARGET_JOY(0, PMD85_ACT_FIRE)).button ==
          PMD85_PAD_BTN_SOUTH, "reset: fire on South");
    CHECK(!pmd85session_get_str(s, "bindings", "")[0], "reset: nothing persisted");
}

static void bound_keys(pmd85session *s)
{
    char stolen[64];
    const int up2 = PMD85_TARGET_JOY(1, PMD85_ACT_UP), fire2 = PMD85_TARGET_JOY(1, PMD85_ACT_FIRE);
    drained();
    pmd85session_binding_set_key(s, up2, 0x60, stolen, sizeof stolen);   /* Keypad 8 */
    pmd85session_binding_set_key(s, fire2, 0xE4, stolen, sizeof stolen); /* Right Ctrl */

    for (int mode = 0; mode < 2; mode++) {
        pmd85session_set_key_mode(s, mode);
        drained();
        pmd85session_key_event(s, 1, 0x60, 0, '8');
        CHECK(pmd85session_joystick_held(s, 1) == PMD85SESSION_JOY_UP, "mode %d: KP8 holds up", mode);
        expect("a bound key is not the PMD's", "");
        pmd85session_key_event(s, 1, 0xE4, 0, 0);
        CHECK(pmd85session_joystick_held(s, 1) == (PMD85SESSION_JOY_UP | PMD85SESSION_JOY_FIRE),
              "mode %d: and Right Ctrl fires", mode);
        expect("a bound modifier is not the PMD's either", "");
        /* rebinding while held: the release still lets go of what it held */
        pmd85session_binding_set_key(s, PMD85_TARGET_JOY(1, PMD85_ACT_DOWN), 0x60, stolen,
                                     sizeof stolen);
        pmd85session_key_event(s, 0, 0x60, 0, 0);
        CHECK(pmd85session_joystick_held(s, 1) == PMD85SESSION_JOY_FIRE, "mode %d: up let go", mode);
        pmd85session_key_event(s, 0, 0xE4, 0, 0);
        CHECK(pmd85session_joystick_held(s, 1) == 0, "mode %d: all let go", mode);
        pmd85session_binding_set_key(s, up2, 0x60, stolen, sizeof stolen);
        /* an unbound key is still the PMD's */
        pmd85session_key_event(s, 1, 0x14, 0, 'Q');   /* the 2A: Q unshifted in both modes */
        pmd85session_key_event(s, 0, 0x14, 0, 'Q');
        expect("Q", "+14 -14");
    }
    /* letting go of everything lets go of the bound keys too */
    pmd85session_key_event(s, 1, 0x60, 0, 0);
    pmd85session_release_all(s);
    CHECK(pmd85session_joystick_held(s, 1) == 0, "release_all lets go of a bound key");
    pmd85session_set_key_mode(s, PMD85SESSION_KEYS_POSITIONAL);
    pmd85session_bindings_reset(s);
    drained();
}

static void window_keys(pmd85session *s)
{
    const int q = cap(PMD85SESSION_MODEL_2A, "Q"), z = cap(PMD85SESSION_MODEL_2A, "Z");
    const int shift = cap(PMD85SESSION_MODEL_2A, "\xe2\x86\x91");
    const int stop = cap(PMD85SESSION_MODEL_2A, "STOP"), rst = cap(PMD85SESSION_MODEL_2A, "RST");
    drained();
    pmd85session_keyboard_press(s, q, 1);
    expect("Q cap down", "+14");
    pmd85session_keyboard_press(s, q, 0);
    expect("Q cap up", "-14");
    /* Shift latches for the next key, then lets go with it */
    pmd85session_keyboard_press(s, shift, 1);
    pmd85session_keyboard_press(s, shift, 0);
    expect("Shift latched", "+E1");
    CHECK(pmd85session_keyboard_held(s, shift) & 2, "Shift shows latched");
    pmd85session_keyboard_press(s, q, 1);
    expect("shifted Q down", "+14");
    pmd85session_keyboard_press(s, q, 0);
    expect("shifted Q up, Shift with it", "-14 -E1");
    CHECK(!(pmd85session_keyboard_held(s, shift) & 2), "Shift let go");
    /* a second press of a latched key undoes it */
    pmd85session_keyboard_press(s, stop, 1);
    pmd85session_keyboard_press(s, stop, 1);
    expect("STOP latched and unlatched", "+29 -29");
    /* GPMD85's Z/Y swap is on (the default): the Z cap presses the host's Z
     * so that, swapped, the PMD's Z key is down */
    pmd85session_keyboard_press(s, z, 1);
    pmd85session_keyboard_press(s, z, 0);
    expect("Z cap with the swap", "+1D -1D");
    CHECK(pmd85session_keyboard_press(s, rst, 1) == 0, "RST alone doesn't reset");
    CHECK(pmd85session_keyboard_held(s, rst) == 1, "RST shows held");
    CHECK(pmd85session_keyboard_press(s, rst, 0) == 0, "RST up");
    CHECK(pmd85session_keyboard_held(s, rst) == 0, "RST let go");
    expect("RST is the frontend's", "");
    pmd85session_keyboard_press(s, shift, 1);
    CHECK(pmd85session_keyboard_press(s, rst, 1) == 1, "Shift + RST resets");
    pmd85session_keyboard_press(s, rst, 0);
    expect("Shift let go with RST", "+E1 -E1");
    CHECK(!(pmd85session_keyboard_held(s, shift) & 2), "Shift unlatched after RST");
    pmd85session_keyboard_press(s, q, 1);
    pmd85session_keyboard_release(s);
    expect("released when hidden", "+14 -14");
}

/* A running 2A: what the window lights is what the matrix shows. */
static void matrix(pmd85session *s, const char *romdir)
{
    pmd85host_config c;
    const int q = cap(PMD85SESSION_MODEL_2A, "Q"), shift = cap(PMD85SESSION_MODEL_2A, "\xe2\x86\x91");
    const int z = cap(PMD85SESSION_MODEL_2A, "Z"), y = cap(PMD85SESSION_MODEL_2A, "Y");
    pmd85host_config_defaults(&c);
    c.model = PMD85SESSION_MODEL_2A;
    c.exchange_zy = 1;
    snprintf(c.monitor, sizeof c.monitor, "%s/monit2A.rom", romdir);
    if (!pmd85host_core_start(&c)) {
        fprintf(stderr, "matrix: no machine (%s), skipped\n", pmd85host_last_error());
        return;
    }
    for (int i = 0; i < 20; i++) pmd85host_core_run_frame();
    CHECK(pmd85session_keyboard_held(s, q) == 0, "nothing held at first");
    pmd85session_keyboard_press(s, q, 1);
    for (int i = 0; i < 3; i++) pmd85host_core_run_frame();
    CHECK(pmd85session_keyboard_held(s, q) & 1, "the matrix shows Q");
    pmd85session_keyboard_press(s, q, 0);
    for (int i = 0; i < 3; i++) pmd85host_core_run_frame();
    CHECK(!(pmd85session_keyboard_held(s, q) & 1), "and lets it go");
    /* a host key lights its cap too: the host's Shift is the PMD's */
    pmd85session_key_event(s, 1, 0xE1, 0, 0);
    for (int i = 0; i < 3; i++) pmd85host_core_run_frame();
    CHECK(pmd85session_keyboard_held(s, shift) & 1, "host Shift lights the Shift cap");
    pmd85session_key_event(s, 0, 0xE1, 0, 0);
    /* the Z cap is the PMD's Z with the swap on, not its Y */
    pmd85session_keyboard_press(s, z, 1);
    for (int i = 0; i < 3; i++) pmd85host_core_run_frame();
    CHECK((pmd85session_keyboard_held(s, z) & 1) && !(pmd85session_keyboard_held(s, y) & 1),
          "Z cap lights Z");
    pmd85session_keyboard_press(s, z, 0);
    for (int i = 0; i < 3; i++) pmd85host_core_run_frame();
    pmd85host_core_stop();
    CHECK(pmd85session_keyboard_held(s, q) == 0, "no machine, nothing held");
}

static int write_roms(const char *dir)
{
    for (int i = 0; i < pmd85_embedded_rom_count; i++) {
        char p[1200];
        FILE *f;
        snprintf(p, sizeof p, "%s/%s", dir, pmd85_embedded_roms[i].name);
        f = fopen(p, "wb");
        if (!f) return -1;
        fwrite(pmd85_embedded_roms[i].data, 1, pmd85_embedded_roms[i].size, f);
        fclose(f);
    }
    return pmd85_embedded_rom_count > 0 ? 0 : -1;
}

int main(void)
{
    char dir[1024], cfg[1100], data[1100], roms[1100];
    pmd85session_paths paths;
    pmd85session *s;

    sticks();
    hits();
    art();

    if (test_mkdtemp(dir, sizeof dir, "pmd85-controls") != 0) return 77;
    snprintf(cfg, sizeof cfg, "%s/config", dir);
    snprintf(data, sizeof data, "%s/data", dir);
    snprintf(roms, sizeof roms, "%s/data", dir);
    memset(&paths, 0, sizeof paths);
    paths.config_dir = cfg;
    paths.data_dir = data;
    paths.fujinet_lib = "";
    s = pmd85session_new(&paths);
    CHECK(s != NULL, "pmd85session_new");
    if (s) {
        bindings(s);
        pmd85session_free(s);
    }
    s = pmd85session_new(&paths);
    if (s) {
        reloaded(s);
        pmd85session_set_model(s, PMD85SESSION_MODEL_2A);
        bound_keys(s);
        window_keys(s);
        if (write_roms(roms) == 0)
            matrix(s, roms);
        pmd85session_free(s);
    }
    test_rmtree(dir);

    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("controls: ok\n");
    return 0;
}
