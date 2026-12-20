/*
 * controls.c -- the Controllers window's two scenes (pmd85controls.h): what
 * to draw, as a display list, and what a click landed on. Millimetres.
 *
 *   JOYSTICKS: two Irisa K20 joysticks (the user's photos), side by side,
 *   each under its caption:
 *
 *        Joystick 1 · GPIO A          Joystick 2 · GPIO B
 *       +----------------------+     +----------------------+
 *       |  .--------------.    |     |                      |
 *       |  |   ( (O) )    |    |     |        ...           |   grey case,
 *       |  |  ||||||||||  |    |     |                      |   the dome in
 *       |  |  ||||||||||  |    |     |                      |   its seat, a
 *       |  '--------------'    |     |                      |   ribbed panel
 *       +--)-------[=FIRE=]----+     +----------------------+
 *          cable    red button on the front edge
 *
 *   The dome (and the groove round it) is the stick: a drag from its centre
 *   steers, eight ways. The fire button answers on the whole front of the
 *   case round it, wider than the red part, as the user asked; a right click
 *   anywhere on a K20 fires too (the frontends).
 *
 *   KEYBOARD: the PMD 85's own keyboard in a strip of its dark grey case
 *   (the photos and the modelled 85-1 for colours): the TESLA mark and the
 *   model badge, the three vents, the recessed field with the keys
 *   (pmd_keycaps_table.h, generated from GPMD85's layouts), the space bar
 *   and the three LEDs (yellow: the speaker; red; green: power).
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pmd85controls.h"
#include "pmd85session.h"
#include "pmd_keycaps_table.h"
#include "session_internal.h"

#define PI_F 3.14159265f

/* ---- targets ------------------------------------------------------------------ */

unsigned pmd85_action_bit(int act)
{
    switch (act) {
    case PMD85_ACT_UP:    return PMD85SESSION_JOY_UP;
    case PMD85_ACT_DOWN:  return PMD85SESSION_JOY_DOWN;
    case PMD85_ACT_LEFT:  return PMD85SESSION_JOY_LEFT;
    case PMD85_ACT_RIGHT: return PMD85SESSION_JOY_RIGHT;
    case PMD85_ACT_FIRE:  return PMD85SESSION_JOY_FIRE;
    }
    return 0;
}

static const char *const k_act_names[PMD85_ACT_PER_PORT] = {
    "Up", "Down", "Left", "Right", "Fire"
};

const char *pmd85_target_short_name(int target)
{
    if (target < 0 || target >= PMD85_TARGET_COUNT) return "";
    return k_act_names[PMD85_TARGET_ACT(target)];
}

const char *pmd85_target_name(int target)
{
    static const char *const names[PMD85_TARGET_COUNT] = {
        "Joystick 1: Up", "Joystick 1: Down", "Joystick 1: Left",
        "Joystick 1: Right", "Joystick 1: Fire",
        "Joystick 2: Up", "Joystick 2: Down", "Joystick 2: Left",
        "Joystick 2: Right", "Joystick 2: Fire",
    };
    if (target < 0 || target >= PMD85_TARGET_COUNT) return "";
    return names[target];
}

unsigned pmd85_stick_from_vector(float dx, float dy, float radius)
{
    const float len = sqrtf(dx * dx + dy * dy);
    int sector;
    static const unsigned k_dirs[8] = {
        PMD85SESSION_JOY_RIGHT,
        PMD85SESSION_JOY_RIGHT | PMD85SESSION_JOY_DOWN,
        PMD85SESSION_JOY_DOWN,
        PMD85SESSION_JOY_DOWN | PMD85SESSION_JOY_LEFT,
        PMD85SESSION_JOY_LEFT,
        PMD85SESSION_JOY_LEFT | PMD85SESSION_JOY_UP,
        PMD85SESSION_JOY_UP,
        PMD85SESSION_JOY_UP | PMD85SESSION_JOY_RIGHT,
    };
    if (radius <= 0.0f || len < radius * 0.2f)
        return 0;
    /* +y is down: atan2 of the screen vector, 0 = right, clockwise */
    sector = (int)floorf(atan2f(dy, dx) / (PI_F / 4.0f) + 0.5f);
    return k_dirs[(sector + 8) & 7];
}

int pmd85_stick_target(int port, float dx, float dy, float radius)
{
    int act;
    if (port < 0 || port >= PMD85_JOYSTICKS) return -1;
    if (radius <= 0.0f || sqrtf(dx * dx + dy * dy) < radius * 0.2f)
        return -1;
    if (fabsf(dx) > fabsf(dy))
        act = dx > 0 ? PMD85_ACT_RIGHT : PMD85_ACT_LEFT;
    else
        act = dy > 0 ? PMD85_ACT_DOWN : PMD85_ACT_UP;
    return PMD85_TARGET_JOY(port, act);
}

/* ---- the display list's emitter ------------------------------------------------- */

typedef struct {
    pmd85_art *out;
    int n, max;
    float ox, oy;      /* origin of what is being drawn */
    float alpha;       /* 1, or less for a dimmed part */
} em;

static uint32_t fade(const em *e, uint32_t c)
{
    uint32_t a;
    if (e->alpha >= 1.0f || c == PMD85_ART_THEME_FG) return c;
    a = (uint32_t)((float)(c >> 24) * e->alpha + 0.5f);
    return (c & 0x00FFFFFFu) | (a << 24);
}

static pmd85_art *push(em *e, int op)
{
    pmd85_art *a;
    if (!e->out || e->n >= e->max) {
        e->n++;            /* counted, so a too small buffer shows */
        return NULL;
    }
    a = &e->out[e->n++];
    memset(a, 0, sizeof *a);
    a->op = (uint8_t)op;
    return a;
}

static void rect(em *e, float x, float y, float w, float h, float r,
                 uint32_t fill, uint32_t stroke, float lw)
{
    pmd85_art *a = push(e, PMD85_ART_RECT);
    if (!a) return;
    a->x = e->ox + x; a->y = e->oy + y; a->w = w; a->h = h; a->r = r;
    a->fill = fade(e, fill); a->stroke = fade(e, stroke); a->lw = lw;
}

static void circle(em *e, float x, float y, float r, uint32_t fill, uint32_t stroke, float lw)
{
    pmd85_art *a = push(e, PMD85_ART_CIRCLE);
    if (!a) return;
    a->x = e->ox + x; a->y = e->oy + y; a->w = r;
    a->fill = fade(e, fill); a->stroke = fade(e, stroke); a->lw = lw;
}

static void poly(em *e, int op, const float *pts, int n, uint32_t fill, uint32_t stroke, float lw)
{
    pmd85_art *a = push(e, op);
    if (!a) return;
    if (n > PMD85_ART_MAX_PTS) n = PMD85_ART_MAX_PTS;
    a->npts = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        a->pts[2 * i] = e->ox + pts[2 * i];
        a->pts[2 * i + 1] = e->oy + pts[2 * i + 1];
    }
    a->fill = op == PMD85_ART_LINE ? 0 : fade(e, fill);
    a->stroke = fade(e, stroke);
    a->lw = lw;
}

static void line2(em *e, float x0, float y0, float x1, float y1, uint32_t stroke, float lw)
{
    const float p[4] = { x0, y0, x1, y1 };
    poly(e, PMD85_ART_LINE, p, 2, 0, stroke, lw);
}

static void text(em *e, float x, float y, float size, int align, int bold, float stretch,
                 uint32_t colour, const char *s)
{
    pmd85_art *a = push(e, PMD85_ART_TEXT);
    if (!a) return;
    a->x = e->ox + x; a->y = e->oy + y; a->h = size; a->w = stretch;
    a->align = (uint8_t)align; a->bold = (uint8_t)bold;
    a->fill = fade(e, colour);
    snprintf(a->text, sizeof a->text, "%s", s ? s : "");
}

/* A ring sector between radii r0 and r1, centred on angle `mid` (radians,
 * screen: 0 right, +pi/2 down), `half` either side. */
static void sector(em *e, float cx, float cy, float r0, float r1, float mid, float half,
                   uint32_t fill, uint32_t stroke, float lw)
{
    float p[2 * PMD85_ART_MAX_PTS];
    const int steps = PMD85_ART_MAX_PTS / 2 - 1;     /* points per arc - 1 */
    int n = 0;
    for (int i = 0; i <= steps; i++) {
        const float t = mid - half + 2.0f * half * (float)i / (float)steps;
        p[2 * n] = cx + r1 * cosf(t); p[2 * n + 1] = cy + r1 * sinf(t); n++;
    }
    for (int i = steps; i >= 0; i--) {
        const float t = mid - half + 2.0f * half * (float)i / (float)steps;
        p[2 * n] = cx + r0 * cosf(t); p[2 * n + 1] = cy + r0 * sinf(t); n++;
    }
    poly(e, PMD85_ART_POLY, p, n, fill, stroke, lw);
}

static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    uint32_t out = a & 0xFF000000u;
    for (int sh = 0; sh < 24; sh += 8) {
        const float ca = (float)((a >> sh) & 0xFF), cb = (float)((b >> sh) & 0xFF);
        out |= (uint32_t)(ca + (cb - ca) * t + 0.5f) << sh;
    }
    return out;
}

#define ACCENT   (0xFF000000u | PMD85_ACCENT_RGB)
#define OPAQUE(rgb) (0xFF000000u | (uint32_t)(rgb))

/* ---- the K20 ------------------------------------------------------------------------
 * From the photos (a 900 x 1200 shot from above): the case about 70 x 112
 * mm, the dome 22 mm across in a seat 27 mm across, ribs whose ends follow a
 * circle round the seat, the cable and the red button on the front edge.
 * Drawn with the front edge at the top: the stick's Up is towards the button,
 * as the joystick is held. The dome sits a quarter of the case from the back
 * edge (the bottom here); the cable leaves the front right of centre, the
 * button is to its left. */

#define K20_W      70.0f
#define K20_H     112.0f
#define K20_GAP    34.0f
#define K20_MARGIN  6.0f
#define K20_ABOVE  15.0f    /* the button and the cable above */
#define K20_CAP    13.0f    /* the caption below */
#define DOME_CX    35.0f
#define DOME_CY    76.0f
#define DOME_R     22.0f
#define SEAT_R     26.0f
#define RIB_R      28.0f    /* the ribs end on this circle round the dome */
#define U_X         4.5f    /* the recessed U: its sides, */
#define U_TOP       6.0f    /* its top edge (at the button end), */
#define U_CORNER    4.0f    /* its top corners, */
#define U_R        30.5f    /* its bottom: a half ring round the dome */
#define STICK_REACH 11.0f   /* how far a held direction moves the cap */
#define FIRE_X      7.0f
#define FIRE_W     37.0f
#define CABLE_X    59.0f

#define K20_CASE   OPAQUE(0xCDCFCB)
#define K20_EDGE   OPAQUE(0x9A9C98)
#define K20_RIB    OPAQUE(0xA9ABA7)
#define K20_RIBLT  OPAQUE(0xE2E4E0)
#define K20_SEAT   OPAQUE(0xC2C4C0)
#define K20_U      OPAQUE(0xC4C6C2)
#define K20_DOME   OPAQUE(0xD8DAD6)
#define K20_SHAFT  OPAQUE(0xBDBFBB)
#define K20_SHAFTD OPAQUE(0x8C8E8A)
#define K20_RED    OPAQUE(0xC4283A)
#define K20_REDD   OPAQUE(0x8A1626)
#define K20_COLLAR OPAQUE(0xA52232)
#define K20_CABLE  OPAQUE(0x8D949B)

static void k20_origin(int port, float *x, float *y)
{
    *x = K20_MARGIN + (float)port * (K20_W + K20_GAP);
    *y = K20_ABOVE;
}

/* The direction a target's sector points at (screen radians). */
static float act_angle(int act)
{
    switch (act) {
    case PMD85_ACT_UP:    return -PI_F / 2.0f;
    case PMD85_ACT_DOWN:  return PI_F / 2.0f;
    case PMD85_ACT_LEFT:  return PI_F;
    default:              return 0.0f;
    }
}

static void binding_card(em *e, int port, const pmd85_controls_state *st, int target_hi)
{
    /* the bindings on the ribbed panel: a dark card, a line a target */
    const float x = 9.0f, y = 9.0f, w = K20_W - 18.0f, lh = 6.6f;
    rect(e, x, y, w, lh * PMD85_ACT_PER_PORT + 3.0f, 2.5f, 0xD8202326u, 0, 0);
    for (int a = 0; a < PMD85_ACT_PER_PORT; a++) {
        const int t = PMD85_TARGET_JOY(port, a);
        const float by = y + 2.0f + lh * (float)a + lh * 0.72f;
        const uint32_t ink = t == target_hi ? OPAQUE(0xA9C7E8) : OPAQUE(0xF2F2F0);
        if (t == target_hi)
            rect(e, x + 1.0f, y + 1.6f + lh * (float)a, w - 2.0f, lh, 1.5f,
                 0xC0000000u | PMD85_ACCENT_RGB, 0, 0);
        text(e, x + 2.5f, by, 3.6f, 0, 1, 1.0f, ink, k_act_names[a]);
        text(e, x + w - 2.5f, by, 3.6f, 2, 0, 1.0f, ink,
             st->bind[t][0] ? st->bind[t] : "\xe2\x80\x94");
    }
}

static void draw_k20(em *e, int port, const pmd85_controls_state *st,
                     const pmd85_controls_view *v)
{
    const unsigned held = st->held[port];
    const int present = (st->joysticks >> port) & 1;
    const int map_t = v->map == 2 ? v->map_target : -1;
    const int map_here = map_t >= 0 && PMD85_TARGET_PORT(map_t) == port;
    float ox, oy;
    float sx, sy;          /* the cap's offset from the dome's centre */

    k20_origin(port, &ox, &oy);
    e->ox = ox; e->oy = oy;

    /* caption, under the case */
    {
        char cap[40];
        snprintf(cap, sizeof cap, "Joystick %d \xc2\xb7 GPIO %c", port + 1, 'A' + port);
        e->alpha = 1.0f;
        text(e, K20_W / 2.0f, K20_H + K20_CAP - 3.5f, 4.2f, 1, 1, 1.0f, PMD85_ART_THEME_FG, cap);
    }

    e->alpha = (!present || (v->map == 2 && !map_here)) ? 0.38f : 1.0f;

    /* the shadow; the cable leaving the front edge, and its grommet */
    rect(e, 1.4f, 2.0f, K20_W, K20_H, 5.0f, 0x38000000u, 0, 0);
    {
        const float c[] = { CABLE_X, 1.0f, CABLE_X + 0.2f, -4.5f, CABLE_X + 1.6f, -8.5f,
                            CABLE_X + 4.5f, -11.5f, CABLE_X + 9.0f, -13.5f };
        poly(e, PMD85_ART_LINE, c, 5, 0, K20_CABLE, 3.8f);
        poly(e, PMD85_ART_LINE, c, 5, 0, 0x40FFFFFFu, 1.0f);
    }
    rect(e, 0.0f, 0.0f, K20_W, K20_H, 5.0f, K20_CASE, K20_EDGE, 0.6f);
    rect(e, 0.9f, 0.9f, K20_W - 1.8f, K20_H - 1.8f, 4.3f, 0, 0x70FFFFFFu, 0.6f);
    rect(e, CABLE_X - 2.4f, -1.3f, 4.8f, 2.4f, 1.0f, K20_CASE, K20_EDGE, 0.4f);

    /* the raised U: straight sides, tight corners at the button end, its
     * bottom a half ring round the dome's seat; light from the top left, so
     * its top and left edges catch it and it casts a shadow down and right */
    {
        float u[2 * PMD85_ART_MAX_PTS], o[2 * PMD85_ART_MAX_PTS];
        int n = 0, m = 0;
        const float r = U_CORNER, xl = U_X, xr = K20_W - U_X;
        /* top left corner, top right corner (three points each) */
        const float corner[3][2] = { { 0.0f, 1.0f }, { 0.2929f, 0.2929f }, { 1.0f, 0.0f } };
        for (int i = 0; i < 3; i++) {
            u[2 * n] = xl + r * corner[i][0]; u[2 * n + 1] = U_TOP + r * corner[i][1]; n++;
        }
        for (int i = 2; i >= 0; i--) {
            u[2 * n] = xr - r * corner[i][0]; u[2 * n + 1] = U_TOP + r * corner[i][1]; n++;
        }
        /* down the right side, round the bottom, up the left side */
        for (int i = 0; i <= 33; i++) {            /* 34 points: a smooth half circle */
            const float a = PI_F * (float)i / 33.0f;
            u[2 * n] = DOME_CX + U_R * cosf(a); u[2 * n + 1] = DOME_CY + U_R * sinf(a); n++;
        }
        for (int i = 0; i < n; i++) {               /* the cast shadow */
            o[2 * i] = u[2 * i] + 0.5f; o[2 * i + 1] = u[2 * i + 1] + 0.6f;
        }
        poly(e, PMD85_ART_POLY, o, n, 0x24000000u, 0x24000000u, 0.8f);
        poly(e, PMD85_ART_POLY, u, n, K20_U, K20_EDGE, 0.7f);
        /* the lit edges inside: up the left side and along the top */
        o[2 * m] = xl + 0.6f; o[2 * m + 1] = DOME_CY; m++;
        for (int i = 0; i < 6; i++) {
            o[2 * m] = u[2 * i] + (i < 3 ? 0.6f : -0.6f); o[2 * m + 1] = u[2 * i + 1] + 0.6f; m++;
        }
        poly(e, PMD85_ART_LINE, o, m, 0, 0xB0FFFFFFu, 0.8f);
    }

    /* the ribs, from the U's top edge down to a circle round the seat */
    for (float x = 7.4f; x <= K20_W - 7.0f; x += 2.6f) {
        const float dx = x - DOME_CX;
        float start = U_TOP + 1.0f, end;
        if (x < U_X + U_CORNER || x > K20_W - U_X - U_CORNER) {
            const float cx = x < K20_W / 2.0f ? U_X + U_CORNER : K20_W - U_X - U_CORNER;
            const float d = x - cx;
            start = U_TOP + U_CORNER - sqrtf(U_CORNER * U_CORNER - d * d) + 1.0f;
        }
        end = fabsf(dx) < RIB_R ? DOME_CY - sqrtf(RIB_R * RIB_R - dx * dx) : DOME_CY;
        line2(e, x, start, x, end, K20_RIB, 0.75f);
        line2(e, x + 0.75f, start + 0.3f, x + 0.75f, end - 0.4f, K20_RIBLT, 0.5f);
    }

    /* the seat, the lit directions in its groove, the dome */
    circle(e, DOME_CX, DOME_CY, SEAT_R, K20_SEAT, K20_EDGE, 0.7f);
    for (int a = PMD85_ACT_UP; a <= PMD85_ACT_RIGHT; a++) {
        const int t = PMD85_TARGET_JOY(port, a);
        const int lit = (held & pmd85_action_bit(a)) != 0;
        const int hover = v->hover.kind == PMD85_HIT_STICK && v->hover.port == port &&
                          v->map == 1;
        if (lit)
            sector(e, DOME_CX, DOME_CY, DOME_R + 0.4f, SEAT_R - 0.4f, act_angle(a),
                   PI_F / 4.4f, ACCENT, 0, 0);
        if (t == map_t)
            sector(e, DOME_CX, DOME_CY, DOME_R + 0.4f, SEAT_R - 0.4f, act_angle(a),
                   PI_F / 4.4f, 0x90000000u | PMD85_ACCENT_RGB, ACCENT, 1.0f);
        else if (v->map == 1 && present)
            sector(e, DOME_CX, DOME_CY, DOME_R + 0.4f, SEAT_R - 0.4f, act_angle(a),
                   PI_F / 4.4f, hover ? 0x40000000u | PMD85_ACCENT_RGB : 0, ACCENT, 0.5f);
    }
    if (v->hover.kind == PMD85_HIT_STICK && v->hover.port == port && v->map == 0 && present)
        circle(e, DOME_CX, DOME_CY, SEAT_R + 0.3f, 0, 0x90000000u | PMD85_ACCENT_RGB, 0.8f);
    circle(e, DOME_CX, DOME_CY, DOME_R, K20_DOME, K20_EDGE, 0.6f);
    circle(e, DOME_CX - 5.5f, DOME_CY - 6.5f, 10.0f, 0x38FFFFFFu, 0, 0);
    circle(e, DOME_CX, DOME_CY, 8.6f, OPAQUE(0xB3B5B1), K20_EDGE, 0.5f);
    circle(e, DOME_CX, DOME_CY, 6.4f, K20_COLLAR, K20_REDD, 0.4f);
    circle(e, DOME_CX, DOME_CY, 3.6f, OPAQUE(0x6E141E), 0, 0);

    /* the stick: seen from above the player, its top leans away a little;
     * a held direction moves it that way */
    sx = 0.0f; sy = -5.0f;
    {
        float dx = 0.0f, dy = 0.0f;
        if (held & PMD85SESSION_JOY_LEFT) dx -= 1.0f;
        if (held & PMD85SESSION_JOY_RIGHT) dx += 1.0f;
        if (held & PMD85SESSION_JOY_UP) dy -= 1.0f;
        if (held & PMD85SESSION_JOY_DOWN) dy += 1.0f;
        if (dx != 0.0f && dy != 0.0f) { dx *= 0.7071f; dy *= 0.7071f; }
        sx += dx * STICK_REACH; sy += dy * STICK_REACH;
    }
    {
        const float bx = DOME_CX, by = DOME_CY;
        const float tx = DOME_CX + sx, ty = DOME_CY + sy;
        float ux = tx - bx, uy = ty - by, len = sqrtf(ux * ux + uy * uy), nx, ny;
        if (len < 0.01f) { ux = 0.0f; uy = -1.0f; len = 1.0f; } else { ux /= len; uy /= len; }
        nx = -uy; ny = ux;
        /* the thin lower shaft, then the ribbed grip */
        {
            const float mx = bx + ux * len * 0.30f, my = by + uy * len * 0.30f;
            const float lo[] = { bx + nx * 2.4f, by + ny * 2.4f, mx + nx * 2.8f, my + ny * 2.8f,
                                 mx - nx * 2.8f, my - ny * 2.8f, bx - nx * 2.4f, by - ny * 2.4f };
            const float gr[] = { mx + nx * 4.6f, my + ny * 4.6f, tx + nx * 5.2f, ty + ny * 5.2f,
                                 tx - nx * 5.2f, ty - ny * 5.2f, mx - nx * 4.6f, my - ny * 4.6f };
            poly(e, PMD85_ART_POLY, lo, 4, K20_SHAFT, K20_SHAFTD, 0.4f);
            if (len > 2.0f) {
                poly(e, PMD85_ART_POLY, gr, 4, K20_SHAFT, K20_SHAFTD, 0.4f);
                for (int i = -2; i <= 2; i++) {
                    const float f = (float)i * 1.7f;
                    line2(e, mx + nx * f * 0.9f, my + ny * f * 0.9f, tx + nx * f, ty + ny * f,
                          0x50000000u, 0.35f);
                }
            }
        }
        /* the cap: a flat top with a rounded edge, not a ball */
        circle(e, tx, ty, 6.2f, OPAQUE(0xA61E2F), K20_REDD, 0.5f);
        circle(e, tx, ty, 5.0f, OPAQUE(0xCC2E3E), 0, 0);
        sector(e, tx, ty, 5.0f, 5.9f, -3.0f * PI_F / 4.0f, PI_F / 3.0f, 0x55FFFFFFu, 0, 0);
    }

    /* the fire button on the front edge */
    {
        const int lit = (held & PMD85SESSION_JOY_FIRE) != 0;
        const int t = PMD85_TARGET_JOY(port, PMD85_ACT_FIRE);
        const int hover = v->hover.kind == PMD85_HIT_FIRE && v->hover.port == port;
        uint32_t stroke = K20_REDD;
        float lw = 0.5f;
        if (lit || t == map_t) { stroke = ACCENT; lw = 1.2f; }
        else if (hover && present) { stroke = 0xC0000000u | PMD85_ACCENT_RGB; lw = 0.9f; }
        else if (v->map == 1 && present) { stroke = ACCENT; lw = 0.6f; }
        rect(e, FIRE_X, -3.2f, FIRE_W, 4.6f, 0.9f,
             lit ? OPAQUE(0xF0505E) : K20_RED, stroke, lw);
        rect(e, FIRE_X + 1.0f, -2.7f, FIRE_W - 2.0f, 1.0f, 0.4f, 0x40FFFFFFu, 0, 0);
    }

    if (present && (v->show_bindings || v->map))
        binding_card(e, port, st, map_t);

    /* why a joystick is missing */
    if (!present) {
        const char *why = !st->joystick_interface ? "Joystick interface off"
                        : (port == 0 && st->pmd32) ? "Port A: PMD 32" : "Not connected";
        e->alpha = 1.0f;
        rect(e, 6.0f, 30.0f, K20_W - 12.0f, 10.0f, 3.0f, 0xE0202326u, 0, 0);
        text(e, K20_W / 2.0f, 36.6f, 3.8f, 1, 1, 1.0f, OPAQUE(0xF2F2F0), why);
    }
    e->alpha = 1.0f;
}

/* ---- the keyboard ---------------------------------------------------------------------
 * One PMD 85 keyboard for every model, in the modelled 85-1's colours (the
 * real machines' keys have faded unevenly). */

#define KP        19.05f   /* the key pitch, mm */
#define KB_LEFT   (1.285f * KP)   /* the case strip's edge left of the keys */
#define KB_TOP    (3.8f * KP)   /* ... above the top row */
#define KB_W      (19.135f * KP)
#define KB_H      (11.0f * KP)

#define KB_CASE    OPAQUE(0x575654)
#define KB_FIELD   OPAQUE(0x504F4D)
#define KB_DARKLN  OPAQUE(0x3C3B39)
#define KB_LIGHTLN 0x30FFFFFFu
#define KB_INK     OPAQUE(0xF4F4F2)
#define KB_BADGE   OPAQUE(0xE6E6E4)

#define N_CAPS ((int)(sizeof k_caps / sizeof k_caps[0]))
_Static_assert((int)PMD_CAP_LATCH == (int)CONTROLS_CAP_LATCH && (int)PMD_CAP_RESET == (int)CONTROLS_CAP_RESET,
               "the keycap kinds");

static int cap_present(int model, const pmd_keycap *c)
{
    if (c->kind == PMD_CAP_RESET) return 1;
    return model == PMD85SESSION_MODEL_MATO ? c->usage_mato != 0 : c->usage != 0;
}

int pmd85_keycap_count(int model)
{
    (void)model;
    return N_CAPS;
}

int pmd85_keycap_info(int model, int index, const char **label, const char **shifted)
{
    if (index < 0 || index >= N_CAPS) {
        if (label) *label = "";
        if (shifted) *shifted = NULL;
        return 0;
    }
    if (label) *label = k_caps[index].label;
    if (shifted) *shifted = k_caps[index].shifted;
    return cap_present(model, &k_caps[index]);
}

int controls_keycap(int model, int index, unsigned *usage, int *kind, int *col, int *mask)
{
    const pmd_keycap *c;
    const int mato = model == PMD85SESSION_MODEL_MATO;
    if (index < 0 || index >= N_CAPS) return 0;
    c = &k_caps[index];
    /* the generator's PMD_CAP_* kinds are session_internal.h's CONTROLS_CAP_* */
    if (kind) *kind = c->kind;
    if (usage) *usage = mato ? c->usage_mato : c->usage;
    if (col) *col = mato ? c->col_mato : c->col;
    if (mask) *mask = mato ? c->mask_mato : c->mask;
    return 1;
}

/* What the cap's top face is, its skirt, by colour group. */
static void cap_colours(int colour, uint32_t *top, uint32_t *skirt)
{
    switch (colour) {
    case PMD_CAP_FUNCTION:
        *top = OPAQUE(0x6894B9); *skirt = OPAQUE(0x4A7399);
        break;
    case PMD_CAP_RED:
        *top = OPAQUE(0xCC4846); *skirt = OPAQUE(0x9C2E2C);
        break;
    default:
        *top = OPAQUE(0x3A3A3A); *skirt = OPAQUE(0x262626);
        break;
    }
}

/* "K5" -> a large K and a subscript digit */
static int is_kkey(const char *l)
{
    return l[0] == 'K' && l[1] >= '0' && l[1] <= '9';
}

static void draw_legend(em *e, const pmd_keycap *c, float x, float y, float w, float h,
                        uint32_t ink)
{
    const char *l = c->label;
    const float cx = x + w / 2.0f;
    const size_t len = strlen(l);
    if (!l[0]) return;
    if (c->shifted && strcmp(l, "INS") == 0) {             /* PTL over INS */
        text(e, cx, y + h * 0.42f, 3.6f, 1, 1, 1.0f, ink, c->shifted);
        text(e, cx, y + h * 0.80f, 3.6f, 1, 1, 1.0f, ink, l);
    } else if (c->shifted) {                               /* "!" over "1" */
        text(e, x + 1.4f, y + 5.4f, 5.2f, 0, 1, 1.0f, ink, c->shifted);
        text(e, x + w - 1.6f, y + h - 1.9f, 6.2f, 2, 1, 1.0f, ink, l);
    } else if (is_kkey(l)) {
        text(e, cx + 0.6f, y + h * 0.66f, 7.0f, 2, 1, 1.0f, ink, "K");
        text(e, cx + 0.9f, y + h * 0.66f + 1.6f, 4.2f, 0, 1, 1.0f, ink, l + 1);
    } else if (len == 1 || (unsigned char)l[0] >= 0x80) {  /* a letter, an arrow */
        text(e, cx, y + h * 0.70f, 7.0f, 1, 1, 1.0f, ink, l);
    } else {                                               /* WRK, STOP, EOL ... */
        text(e, cx, y + h * 0.64f, len > 3 ? 3.9f : 4.3f, 1, 1, 1.0f, ink, l);
    }
}

/* The TESLA logo, traced from the company's mark (2000 x 556 artwork, its
 * letters 276 units tall): the ring with the bell and its star, and the
 * block letters. Each shape is a list of points in the artwork's units. */
static const float k_logo_bell_l[] = {
    145, 398, 175, 392, 205, 378, 228, 355, 243, 322, 252, 280, 260, 230, 268, 190,
    280, 170, 293, 165, 293, 205, 280, 215, 270, 240, 260, 300, 248, 355, 234, 390,
    211, 415, 186, 435, 165, 420 };
static const float k_logo_bell_r[] = {
    441, 398, 411, 392, 381, 378, 358, 355, 343, 322, 334, 280, 326, 230, 318, 190,
    306, 170, 293, 165, 293, 205, 306, 215, 316, 240, 326, 300, 338, 355, 352, 390,
    375, 415, 400, 435, 421, 420 };
static const float k_logo_t[] = {
    554, 145, 803, 145, 803, 186, 748, 187, 748, 424, 610, 424, 609, 187, 554, 186 };
static const float k_logo_e[] = {
    845, 148, 1050, 148, 1050, 192, 986, 192, 986, 263, 1050, 263, 1050, 307, 986, 307,
    986, 380, 1050, 380, 1050, 424, 845, 424 };
static const float k_logo_s[] = {
    1329, 148, 1331, 190, 1272, 192, 1248, 202, 1240, 222, 1252, 248, 1300, 308, 1326, 350,
    1333, 385, 1318, 408, 1285, 422, 1240, 424, 1116, 425, 1116, 380, 1172, 380, 1183, 362,
    1170, 338, 1128, 285, 1111, 245, 1115, 205, 1140, 170, 1180, 150 };
static const float k_logo_l[] = {
    1389, 148, 1529, 148, 1529, 380, 1585, 380, 1585, 424, 1389, 424 };
static const float k_logo_a[] = {
    1671, 148, 1812, 150, 1870, 420, 1866, 424, 1728, 424, 1717, 380, 1668, 380, 1660, 412,
    1656, 424, 1612, 424 };
static const float k_logo_a_hole[] = { 1690, 265, 1706, 335, 1674, 335 };

static void logo_shape(em *e, const float *pts, int n, float x, float y, float s,
                       uint32_t fill)
{
    float p[2 * PMD85_ART_MAX_PTS];
    if (n > PMD85_ART_MAX_PTS) n = PMD85_ART_MAX_PTS;
    for (int i = 0; i < n; i++) {
        p[2 * i] = x + (pts[2 * i] - 88.0f) * s;
        p[2 * i + 1] = y + (pts[2 * i + 1] - 424.0f) * s;
    }
    poly(e, PMD85_ART_POLY, p, n, fill, 0, 0);
}

#define LOGO_SHAPE(arr) (arr), (int)(sizeof (arr) / sizeof (arr)[0] / 2)

/* The logo with its letters' baseline at y, its ring's left edge at x,
 * letters `height` mm tall. */
static void tesla_logo(em *e, float x, float y, float height, uint32_t ink, uint32_t ground)
{
    const float s = height / 276.0f;
    const float cx = x + (293.0f - 88.0f) * s, cy = y + (277.0f - 424.0f) * s;
    float star[24];
    circle(e, cx, cy, 197.5f * s, 0, ink, 15.0f * s);
    logo_shape(e, LOGO_SHAPE(k_logo_bell_l), x, y, s, ink);
    logo_shape(e, LOGO_SHAPE(k_logo_bell_r), x, y, s, ink);
    for (int i = 0; i < 12; i++) {           /* the six-pointed star */
        const float r = (i & 1) ? 11.0f : 36.0f;
        const float t = -PI_F / 2.0f + (float)i * PI_F / 6.0f;
        star[2 * i] = cx + r * s * cosf(t);
        star[2 * i + 1] = y + (117.0f - 424.0f) * s + r * s * sinf(t);
    }
    poly(e, PMD85_ART_POLY, star, 12, ink, 0, 0);
    logo_shape(e, LOGO_SHAPE(k_logo_t), x, y, s, ink);
    logo_shape(e, LOGO_SHAPE(k_logo_e), x, y, s, ink);
    logo_shape(e, LOGO_SHAPE(k_logo_s), x, y, s, ink);
    logo_shape(e, LOGO_SHAPE(k_logo_l), x, y, s, ink);
    logo_shape(e, LOGO_SHAPE(k_logo_a), x, y, s, ink);
    logo_shape(e, LOGO_SHAPE(k_logo_a_hole), x, y, s, ground);
}

/* The "PMD 85" badge in the case's squared, extended face (Eurostile-like),
 * drawn rather than typeset, since no toolkit has that face. Measured off a
 * photo of the badge, in units of its letters' height (72): each glyph is
 * rounded rectangles in the ink, the counters cut back in the case colour,
 * and the M a polygon. */
typedef struct { int8_t hole; float x, y, w, h, r; } badge_part;
static const badge_part k_badge[] = {
    /* P */
    { 0, 0, 0, 86, 55, 13 }, { 0, 0, 0, 21, 72, 0 }, { 1, 20, 19, 44, 18, 6 },
    /* D, at 221 */
    { 0, 221, 0, 94, 72, 17 }, { 0, 221, 0, 21, 72, 0 }, { 1, 241, 19, 51, 35, 6 },
    /* 8, at 351: two lobes, the waist where their corners meet */
    { 0, 352, 0, 80, 38, 11 }, { 0, 351, 34, 82, 38, 11 },
    { 1, 372, 17, 39, 10, 4 }, { 1, 371, 43, 41, 13, 4 },
    /* 5, at 445: the bar and stem, the bowl, its counter open to the left
     * and the turned-up foot */
    { 0, 447, 0, 79, 17, 2 }, { 0, 447, 0, 19, 43, 2 }, { 0, 446, 23, 84, 49, 13 },
    { 1, 443, 42, 23, 7, 0 }, { 1, 465, 39, 43, 17, 5 },
};
#define BADGE_W 530.0f
static const float k_badge_m[] = {          /* M, at 91 */
    0, 0, 37, 0, 60, 46, 83, 0, 120, 0, 120, 72, 99, 72, 99, 12,
    69, 72, 51, 72, 21, 12, 21, 72, 0, 72,
};

/* The badge, its right end at x, its baseline at y. */
static void pmd_badge(em *e, float x, float y, float height, uint32_t ink, uint32_t ground)
{
    const float s = height / 72.0f, x0 = x - BADGE_W * s, y0 = y - height;
    float m[sizeof k_badge_m / sizeof k_badge_m[0]];
    const int nm = (int)(sizeof k_badge_m / sizeof k_badge_m[0] / 2);
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < sizeof k_badge / sizeof k_badge[0]; i++) {
            const badge_part *b = &k_badge[i];
            if (b->hole != pass) continue;
            rect(e, x0 + b->x * s, y0 + b->y * s, b->w * s, b->h * s, b->r * s,
                 pass ? ground : ink, 0, 0);
        }
        if (pass) break;
        for (int i = 0; i < nm; i++) {
            m[2 * i] = x0 + (91.0f + k_badge_m[2 * i]) * s;
            m[2 * i + 1] = y0 + k_badge_m[2 * i + 1] * s;
        }
        poly(e, PMD85_ART_POLY, m, nm, ink, 0, 0);
    }
}

static void led(em *e, float x, float y, int on, uint32_t lit, uint32_t off)
{
    const float r = 0.13f * KP;
    circle(e, x, y, r + 0.9f, OPAQUE(0x3A3938), 0x30FFFFFFu, 0.4f);
    if (on)
        circle(e, x, y, r * 1.84f, (lit & 0x00FFFFFFu) | 0x48000000u, 0, 0);
    circle(e, x, y, r, on ? lit : off, 0, 0);
    circle(e, x - r * 0.35f, y - r * 0.35f, r * 0.35f, on ? 0x90FFFFFFu : 0x30FFFFFFu, 0, 0);
}

static float cap_top(const pmd_keycap *c)
{
    return c->kind == PMD_CAP_SPACE ? 5.02f * KP : c->y * KP;
}

static float cap_height(const pmd_keycap *c)
{
    return c->kind == PMD_CAP_SPACE ? 0.96f * KP : KP;
}

static void draw_keyboard(em *e, const pmd85_controls_state *st, const pmd85_controls_view *v)
{
    /* the case strip, origin at the top row's left */
    e->ox = KB_LEFT; e->oy = KB_TOP; e->alpha = 1.0f;
    rect(e, -KB_LEFT, -KB_TOP, KB_W, KB_H, 6.0f, KB_CASE, KB_DARKLN, 0.8f);
    rect(e, -KB_LEFT + 0.8f, -KB_TOP + 0.8f, KB_W - 1.6f, KB_H - 1.6f, 5.4f, 0, KB_LIGHTLN, 0.6f);

    /* the badges, and four vents under them */
    tesla_logo(e, -0.45f * KP, -3.12f * KP, 0.30f * KP, KB_BADGE, KB_CASE);
    pmd_badge(e, 17.0f * KP, -3.12f * KP, 0.30f * KP, KB_BADGE, KB_CASE);
    for (int i = 0; i < 4; i++) {
        const float y = (-2.62f + 0.36f * (float)i) * KP;
        rect(e, -0.5f * KP, y, 17.5f * KP, 0.12f * KP, 0.06f * KP, OPAQUE(0x3A3937), 0, 0);
        line2(e, -0.5f * KP + 1.0f, y + 0.12f * KP + 0.3f, 17.0f * KP, y + 0.12f * KP + 0.3f,
              KB_LIGHTLN, 0.4f);
    }

    /* the recessed field */
    rect(e, -0.815f * KP, -0.35f * KP, 18.065f * KP, 6.95f * KP, 1.5f, KB_FIELD, KB_DARKLN, 0.7f);
    line2(e, -0.815f * KP + 1.0f, 6.6f * KP + 0.6f, 17.25f * KP, 6.6f * KP + 0.6f, KB_LIGHTLN, 0.5f);

    /* the keys */
    for (int i = 0; i < N_CAPS; i++) {
        const pmd_keycap *c = &k_caps[i];
        const int present = cap_present(st->model, c);
        const uint8_t held = st->keys[i];
        const int hover = (v->hover.kind == PMD85_HIT_KEY || v->hover.kind == PMD85_HIT_RESET) &&
                          v->hover.key == i;
        const float x = c->x * KP, w = c->w * KP, y = cap_top(c), h = cap_height(c);
        uint32_t top, skirt;
        cap_colours(c->colour, &top, &skirt);
        e->alpha = present ? 1.0f : 0.35f;
        float dy = 0.0f;
        /* held: lighter, pressed in a little, ringed in the accent -- it
         * shows on the black, the blue and the red keys alike; a latched
         * Shift or STOP keeps only the ring */
        if (held & 1) { top = mix(top, OPAQUE(0xFFFFFF), 0.28f); dy = 0.6f; }
        rect(e, x + 0.7f, y + 0.7f, w - 1.4f, h - 1.4f, 1.6f, skirt, OPAQUE(0x1A1A1A), 0.4f);
        rect(e, x + 2.0f, y + 1.3f + dy, w - 4.0f, h - 4.6f, 1.3f, top,
             (held || (hover && present)) ? ACCENT : 0x26FFFFFFu,
             held ? 1.5f : (hover && present) ? 0.8f : 0.4f);
        if (c->kind != PMD_CAP_SPACE)
            draw_legend(e, c, x + 2.0f, y + 1.3f + dy, w - 4.0f, h - 4.6f, KB_INK);
    }
    e->alpha = 1.0f;

    /* the LEDs: yellow (the speaker), red, green (power) */
    led(e, 5.25f * KP, 5.45f * KP, (st->leds & 1) != 0, OPAQUE(0xFFC21A), OPAQUE(0x5E4F1C));
    led(e, 12.95f * KP, 5.45f * KP, (st->leds & 2) != 0, OPAQUE(0xFF3B2E), OPAQUE(0x55211D));
    led(e, 15.05f * KP, 5.45f * KP, st->running, OPAQUE(0x3DFF5A), OPAQUE(0x1E4526));
}

/* ---- the public side ----------------------------------------------------------------- */

void pmd85_controls_size(int scene, int model, float *w, float *h)
{
    (void)model;
    if (scene == PMD85_SCENE_KEYBOARD) {
        if (w) *w = KB_W;
        if (h) *h = KB_H;
    } else {
        if (w) *w = 2.0f * K20_MARGIN + PMD85_JOYSTICKS * K20_W + K20_GAP;
        if (h) *h = K20_ABOVE + K20_H + K20_CAP;
    }
}

int pmd85_controls_hit(int scene, int model, float x, float y, pmd85_hit *out)
{
    pmd85_hit h;
    memset(&h, 0, sizeof h);
    h.port = -1;
    h.key = -1;
    if (scene == PMD85_SCENE_KEYBOARD) {
        const float kx = x - KB_LEFT, ky = y - KB_TOP;
        for (int i = 0; i < N_CAPS; i++) {
            const pmd_keycap *c = &k_caps[i];
            const float cy = cap_top(c);
            if (kx >= c->x * KP && kx < (c->x + c->w) * KP && ky >= cy && ky < cy + cap_height(c)) {
                if (!cap_present(model, c)) break;
                h.kind = c->kind == PMD_CAP_RESET ? PMD85_HIT_RESET : PMD85_HIT_KEY;
                h.key = i;
                break;
            }
        }
    } else {
        for (int p = 0; p < PMD85_JOYSTICKS && h.kind == PMD85_HIT_NONE; p++) {
            float ox, oy, lx, ly, dx, dy;
            k20_origin(p, &ox, &oy);
            lx = x - ox; ly = y - oy;
            dx = lx - DOME_CX; dy = ly - DOME_CY;
            if (dx * dx + dy * dy <= SEAT_R * SEAT_R) {
                h.kind = PMD85_HIT_STICK;
                h.cx = ox + DOME_CX; h.cy = oy + DOME_CY; h.r = SEAT_R;
            } else if (lx >= -2.0f && lx <= FIRE_X + FIRE_W + 8.0f &&
                       ly >= -6.0f && ly <= 24.0f) {
                h.kind = PMD85_HIT_FIRE;
            } else if (lx >= 0.0f && lx <= K20_W && ly >= 0.0f && ly <= K20_H) {
                h.kind = PMD85_HIT_BODY;
            }
            if (h.kind != PMD85_HIT_NONE) h.port = p;
        }
    }
    if (out) *out = h;
    return h.kind;
}

int pmd85_controls_art(int scene, const pmd85_controls_state *st,
                       const pmd85_controls_view *view, pmd85_art *out, int max)
{
    em e;
    pmd85_controls_view none;
    if (!view) {
        memset(&none, 0, sizeof none);
        view = &none;
    }
    memset(&e, 0, sizeof e);
    e.out = out;
    e.max = max;
    e.alpha = 1.0f;
    if (!st) return 0;
    if (scene == PMD85_SCENE_KEYBOARD) {
        draw_keyboard(&e, st, view);
    } else {
        for (int p = 0; p < PMD85_JOYSTICKS; p++)
            draw_k20(&e, p, st, view);
    }
    return e.n < max ? e.n : max;
}
