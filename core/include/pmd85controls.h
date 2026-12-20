/*
 * pmd85controls.h -- the Controllers window, the same for every toolkit.
 *
 * Two scenes, each in millimetres from its top left:
 *   PMD85_SCENE_JOYSTICKS  two Irisa K20 joysticks (the 4004/482's, GPIO
 *                          A and B), drawn from photos of the real one
 *   PMD85_SCENE_KEYBOARD   the PMD 85's keyboard in its case strip: the
 *                          TESLA and model badges, the keys, the LEDs
 * The core says what to draw as a DISPLAY LIST of primitives (rectangles,
 * circles, polygons, lines, text) and what a click landed on; a frontend
 * only paints the list at its scale, so GNOME, macOS (and whatever comes
 * next) draw the same picture. pmd85_controls_art is pure: everything live
 * comes in through a pmd85_controls_state (pmd85session_controls_state
 * fills one) and a pmd85_controls_view (the window's own: hover, Map mode).
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PMD85CONTROLS_H
#define PMD85CONTROLS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PMD85SESSION_TYPEDEF
#define PMD85SESSION_TYPEDEF
typedef struct pmd85session pmd85session;
#endif

/* ---- targets: what a joystick binding drives ------------------------------ */
typedef enum {
    PMD85_ACT_UP = 0, PMD85_ACT_DOWN, PMD85_ACT_LEFT, PMD85_ACT_RIGHT,
    PMD85_ACT_FIRE, PMD85_ACT_PER_PORT
} pmd85_action;
#define PMD85_JOYSTICKS 2
#define PMD85_TARGET_JOY(port, act) ((port) * PMD85_ACT_PER_PORT + (act))
#define PMD85_TARGET_PORT(t)        ((t) / PMD85_ACT_PER_PORT)
#define PMD85_TARGET_ACT(t)         ((t) % PMD85_ACT_PER_PORT)
#define PMD85_TARGET_COUNT          (PMD85_JOYSTICKS * PMD85_ACT_PER_PORT)
/* The PMD85SESSION_JOY_* bit of an action. */
unsigned pmd85_action_bit(int act);
const char *pmd85_target_name(int target);        /* "Joystick 1: Up" */
const char *pmd85_target_short_name(int target);  /* "Up" */

/* ---- bindings: Map mode --------------------------------------------------------
 * Each target can be driven by one host key and one gamepad button.
 *   - The key is its USB HID usage, the key's position (the frontends' key
 *     events carry it): bound, it drives the joystick in both key modes and
 *     no longer reaches the PMD. Alt and Super/Command are the frontends'
 *     hotkeys and never bindable.
 *   - A pad button bound to a target drives it on the pad's own joystick;
 *     a button bound to nothing keeps its built-in role (the D-pad steers;
 *     South, East, the shoulders and the triggers fire).
 * Rebinding steals: whatever held the key (or, on that joystick, the
 * button) lets go of it, and `stolen` names it. Defaults: no keys (the
 * keyboard is the PMD's), Fire on South. Persisted as setting "bindings",
 * only what differs from the defaults. */
typedef enum {
    PMD85_PAD_BTN_NONE = -1,
    PMD85_PAD_BTN_SOUTH = 0, PMD85_PAD_BTN_EAST, PMD85_PAD_BTN_WEST,
    PMD85_PAD_BTN_NORTH, PMD85_PAD_BTN_BACK, PMD85_PAD_BTN_GUIDE,
    PMD85_PAD_BTN_START, PMD85_PAD_BTN_LEFT_STICK, PMD85_PAD_BTN_RIGHT_STICK,
    PMD85_PAD_BTN_LEFT_SHOULDER, PMD85_PAD_BTN_RIGHT_SHOULDER,
    PMD85_PAD_BTN_DPAD_UP, PMD85_PAD_BTN_DPAD_DOWN, PMD85_PAD_BTN_DPAD_LEFT,
    PMD85_PAD_BTN_DPAD_RIGHT,
    PMD85_PAD_BTN_LEFT_TRIGGER, PMD85_PAD_BTN_RIGHT_TRIGGER,
    PMD85_PAD_BTN_COUNT,
    PMD85_PAD_BTN_RAW_BASE = 64,   /* a plain joystick's button n: RAW_BASE + n */
    PMD85_PAD_BTN_RAW_LAST = 127
} pmd85_pad_button;

typedef struct {
    uint32_t usage;      /* the host key, 0 none */
    int button;          /* pmd85_pad_button, NONE none */
} pmd85_binding;

pmd85_binding pmd85session_binding_get(pmd85session *s, int target);
void pmd85session_binding_set_key(pmd85session *s, int target, uint32_t usage,
                                  char *stolen, int stolensz);
void pmd85session_binding_set_button(pmd85session *s, int target, int button,
                                     char *stolen, int stolensz);
/* The window's Clear: the target's key and its button. */
void pmd85session_binding_clear(pmd85session *s, int target);
/* Every binding back to the defaults. */
void pmd85session_bindings_reset(pmd85session *s);
/* 0 for the keys that can never be bound (Alt, Super/Command). */
int  pmd85session_key_bindable(uint32_t usage);
int  pmd85session_target_for_key(pmd85session *s, uint32_t usage);
int  pmd85session_target_for_button(pmd85session *s, int port, int button);
/* "Left Ctrl", "Keypad 8"; "A" (South), "Button 3" (a plain joystick's). */
int  pmd85session_key_name(uint32_t usage, char *dst, int dstsz);
const char *pmd85_pad_button_name(int button);
/* What drives a target, for a label: "Q · South", "Space", "" for nothing. */
int  pmd85session_binding_label(pmd85session *s, int target, char *dst, int dstsz);

/* Map mode's pad side: after begin, the next button pressed on any pad is
 * kept (and not played) until poll takes it (1, *button); cancel disarms. */
void pmd85session_gamepad_capture_begin(pmd85session *s);
void pmd85session_gamepad_capture_cancel(pmd85session *s);
int  pmd85session_gamepad_capture_poll(pmd85session *s, int *button);

/* ---- scenes ------------------------------------------------------------------ */
typedef enum { PMD85_SCENE_JOYSTICKS = 0, PMD85_SCENE_KEYBOARD } pmd85_scene;

/* The scene's extent in millimetres (the keyboard's depends on the model). */
void pmd85_controls_size(int scene, int model, float *w, float *h);

/* ---- what a click lands on ----------------------------------------------------
 *   STICK  a K20's dome: drag from (cx, cy) -- pmd85_stick_from_vector(dx, dy,
 *          r) is what it holds; in Map mode the direction picked
 *   FIRE   the fire button, with the front of the case round it
 *   BODY   the rest of a K20 (a right click there fires)
 *   KEY    keycap `key` (pmd85session_keyboard_press)
 *   RESET  the RST cap: the machine's RESET, the frontend's action */
typedef enum {
    PMD85_HIT_NONE = 0, PMD85_HIT_STICK, PMD85_HIT_FIRE, PMD85_HIT_BODY,
    PMD85_HIT_KEY, PMD85_HIT_RESET
} pmd85_hit_kind;
typedef struct {
    int kind;
    int port;          /* STICK, FIRE, BODY */
    int key;           /* KEY, RESET: the cap's index */
    float cx, cy, r;   /* STICK: the dome's centre and the stick's reach */
} pmd85_hit;
int pmd85_controls_hit(int scene, int model, float x, float y, pmd85_hit *out);

/* The PMD85SESSION_JOY_* directions a pointer at (dx, dy) from the stick's
 * centre holds: eight ways, nothing inside a fifth of the radius. The
 * target a Map-mode press picks is the dominant one (pmd85_stick_target). */
unsigned pmd85_stick_from_vector(float dx, float dy, float radius);
int pmd85_stick_target(int port, float dx, float dy, float radius); /* -1 the centre */

/* ---- the keyboard's caps ---------------------------------------------------------
 * The PMD 85's own keyboard on every model (the 85-1's with its blank cap,
 * else the 85-2/3's with { }); a cap the running model has no key for is
 * dimmed and does nothing. */
#define PMD85_KEYCAPS_MAX 96
int pmd85_keycap_count(int model);
/* The cap's legends ("K5", "STOP", "EOL"; shifted the small one above, or
 * NULL); 1 when the model has a key for it. */
int pmd85_keycap_info(int model, int index, const char **label, const char **shifted);
/* A press on a cap with the mouse (down 1) or its release: the key is held
 * until then. Shift and STOP latch instead -- each press toggles them, and
 * they let go after the next key -- since a mouse holds one key at a time.
 * The RST cap is the frontend's: its press returns 1 when Shift is held with
 * it (latched, or a host key), as the machine's RESET wants, and the
 * frontend resets; its release lets go of the latches like a key's. 0
 * otherwise. */
int  pmd85session_keyboard_press(pmd85session *s, int index, int down);
/* Bit 0: the machine's keyboard matrix shows the cap's key held, whatever
 * holds it (a host key, a paste, the mouse; RST: the mouse); bit 1: a
 * latched Shift / STOP. */
int  pmd85session_keyboard_held(pmd85session *s, int index);
/* Let go of what the mouse holds and latched (the window hidden). */
void pmd85session_keyboard_release(pmd85session *s);

/* ---- the live state, and the window's own view ----------------------------------- */
typedef struct {
    int model;                       /* PMD85SESSION_MODEL_* */
    int running;
    unsigned joysticks;              /* pmd85session_joysticks */
    int joystick_interface;          /* the 4004/482 is fitted ("joystick") */
    int pmd32;                       /* the PMD 32 holds port A */
    unsigned held[PMD85_JOYSTICKS];  /* pmd85session_joystick_held */
    int leds;                        /* pmd85session_leds */
    uint8_t keys[PMD85_KEYCAPS_MAX]; /* pmd85session_keyboard_held per cap */
    char bind[PMD85_TARGET_COUNT][24]; /* what is bound ("Q · South"), or "" */
} pmd85_controls_state;

void pmd85session_controls_state(pmd85session *s, pmd85_controls_state *out);

typedef struct {
    pmd85_hit hover;                 /* the part under the pointer (kind NONE: none) */
    int map;                         /* 0 off, 1 armed: pick a target, 2 picked */
    int map_target;                  /* the picked target (map 2) */
    int show_bindings;               /* label each part with what drives it */
} pmd85_controls_view;

/* ---- the display list ----------------------------------------------------------------
 * In painting order. Colours are 0xAARRGGBB; alpha 0 means none.
 *   RECT    x, y, w, h, corner radius r; fill, then stroke of width lw
 *   CIRCLE  centre x, y, radius w; fill, stroke
 *   POLY    npts points in pts (x0, y0, x1, y1 ...), closed; fill, stroke
 *   LINE    the same points, open; stroke only (round caps)
 *   TEXT    text at x, baseline y, size h (the font's em), align 0 left / 1
 *           centre / 2 right of x; bold; w the horizontal stretch (1 normal,
 *           1.3 the badges' wide face); fill is the colour */
typedef enum {
    PMD85_ART_RECT = 0, PMD85_ART_CIRCLE, PMD85_ART_POLY, PMD85_ART_LINE, PMD85_ART_TEXT
} pmd85_art_op;
#define PMD85_ART_MAX_PTS 40
typedef struct {
    uint8_t op, align, bold, npts;
    float x, y, w, h, r;
    uint32_t fill, stroke;
    float lw;
    float pts[2 * PMD85_ART_MAX_PTS];
    char text[24];
} pmd85_art;
#define PMD85_ART_MAX 800
/* A TEXT's fill meaning "the theme's text colour" (the captions sit on the
 * window's own background, light or dark). */
#define PMD85_ART_THEME_FG 0x01000000u

/* Fill out[] (up to max) with the scene's picture; returns the count. */
int pmd85_controls_art(int scene, const pmd85_controls_state *st,
                       const pmd85_controls_view *view, pmd85_art *out, int max);

/* The highlight every part of the window uses (a held key, a lit direction,
 * the Map target): the debugger's blue. */
#define PMD85_ACCENT_RGB 0x557992u

#ifdef __cplusplus
}
#endif

#endif /* PMD85CONTROLS_H */
