/*
 * The Controllers window -- the PMD 85's controls as a player sees them:
 * the two Irisa K20 joysticks (the 4004/482's, GPIO A and B) and, below
 * them when the Keyboard check is on, the PMD 85's keyboard in its case.
 * Both are the core's pictures (pmd85controls.h): a display list painted
 * here with cairo and Pango, hit-tested by the core, so every frontend shows
 * the same thing.
 *
 * Mouse: a press on a K20's dome tilts the stick towards the pointer (eight
 * ways) and a drag follows it; the fire button answers on the front of the
 * case round it; the right button anywhere on a K20 fires. A press on a key
 * holds it; Shift and STOP latch for the next key (the core does that: a
 * mouse holds one key at a time); RST with Shift is the machine's RESET,
 * and lets go of a latched Shift when it comes up. Every press
 * is the raw press and release, and losing the focus or hiding lets go of
 * whatever the mouse holds. On the K20s each button holds its own part, so
 * the right button fires while the left one keeps the stick over (the
 * events come raw, GtkEventControllerLegacy: a gesture is reset by a second
 * button).
 *
 * What the machine sees -- the joysticks from every source, the keyboard
 * matrix, the LEDs -- is polled every frame and painted, so the window is a
 * gamepad and keyboard tester as well.
 *
 * Under each K20, the gamepad that drives it (Automatic, or a pad put on
 * it: the same assignment as Preferences ▸ Input).
 *
 * MAP MODE: Map arms it -- a click on a direction of a stick or on a fire
 * button picks the target, then the next key or gamepad button is bound to
 * it (a toast names what it took that from). Escape backs out a step, Clear
 * takes the picked target's key and button away, Defaults puts every
 * binding back. While armed the K20s show their bindings.
 *
 * Keys typed here go through the main window (pmd85_window_key), so the
 * PMD, the Alt shortcuts and Alt+F9 (which hides this again) behave the same
 * whichever window has the focus -- except in Map mode, where the next key is
 * the binding.
 *
 * FIXED SIZE, FLOATING: the window is not resizable (tiling compositors float
 * it); it changes size only with the Keyboard check. SINGLETON, hidden rather
 * than destroyed; its timer runs only while it is on screen.
 *
 * After fujinet-go-atari800-desktop's Controllers window (Thomas
 * Cherryhomes): its shell, Map mode and pad pickers.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "controllers_window.h"

#include <math.h>
#include <pango/pangocairo.h>
#include <string.h>

#define SCALE 1.7               /* pixels per millimetre */
#define MAX_PADS 8

typedef struct {
    GtkWindow *win;
    Pmd85Window *main;
    pmd85session *session;
    GtkWidget *joys, *kbd, *kbd_revealer;
    GtkWidget *pad_drop[PMD85_JOYSTICKS];
    GtkWidget *pad_note[PMD85_JOYSTICKS];
    GtkWidget *keyboard_check, *bindings_check;
    GtkWidget *map_button, *clear_button, *hint;
    AdwToastOverlay *toasts;
    guint timer;

    pmd85_controls_state st, drawn_st[2];
    pmd85_controls_view view;          /* the joysticks' (hover, Map mode) */
    pmd85_controls_view kview;         /* the keyboard's (hover) */
    pmd85_controls_view drawn_view[2];
    gboolean dirty[2];

    /* what the mouse holds */
    unsigned ptr[PMD85_JOYSTICKS];     /* the bits it holds on each joystick */
    int drag_port;                     /* a stick the primary button drags, -1 none */
    double drag_cx, drag_cy, drag_r;   /* its dome (mm) */
    int fire_port[2];                  /* the K20 each button fires (primary,
                                          secondary), -1 none */
    int key_held;                      /* the cap the mouse holds, -1 none */

    /* Map mode */
    guint swallow_keycode;             /* the key Map took: its repeats and release */
    unsigned pad_gen;
    gboolean pad_resync;               /* a pick was made: the next tick resyncs */
    int npads_listed;
    char pad_names[MAX_PADS * 96 + 8]; /* the names the drop-downs list now */
    gboolean syncing;                  /* filling the drop-downs: no assignments */
} Ctl;

static Ctl *g_ctl;

/* ---- painting the display list ------------------------------------------------ */

static gboolean set_colour(cairo_t *cr, uint32_t c, const GdkRGBA *fg)
{
    if (c == PMD85_ART_THEME_FG) {
        cairo_set_source_rgba(cr, fg->red, fg->green, fg->blue, fg->alpha);
        return TRUE;
    }
    if (!(c >> 24)) return FALSE;
    cairo_set_source_rgba(cr, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0,
                          (c & 0xFF) / 255.0, (c >> 24) / 255.0);
    return TRUE;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    r = fmin(r, fmin(w, h) / 2.0);
    if (r < 0) r = 0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void fill_stroke(cairo_t *cr, const pmd85_art *a, const GdkRGBA *fg)
{
    if (set_colour(cr, a->fill, fg)) cairo_fill_preserve(cr);
    if (a->lw > 0 && set_colour(cr, a->stroke, fg)) {
        cairo_set_line_width(cr, a->lw);
        cairo_stroke_preserve(cr);
    }
    cairo_new_path(cr);
}

static void paint_text(cairo_t *cr, const pmd85_art *a, const GdkRGBA *fg)
{
    PangoLayout *layout;
    PangoFontDescription *fd;
    PangoRectangle ink, logical;
    double stretch = a->w > 0 ? a->w : 1.0, width, x;
    if (!set_colour(cr, a->fill, fg)) return;
    layout = pango_cairo_create_layout(cr);
    fd = pango_font_description_from_string(a->bold ? "Sans Bold" : "Sans");
    /* the em in millimetres, in the user space cairo is scaled to */
    pango_font_description_set_absolute_size(fd, a->h * PANGO_SCALE);
    pango_layout_set_font_description(layout, fd);
    pango_layout_set_text(layout, a->text, -1);
    pango_layout_get_extents(layout, &ink, &logical);
    width = logical.width / (double)PANGO_SCALE * stretch;
    x = a->x - (a->align == 1 ? width / 2.0 : a->align == 2 ? width : 0.0);
    cairo_save(cr);
    cairo_translate(cr, x, a->y - pango_layout_get_baseline(layout) / (double)PANGO_SCALE);
    cairo_scale(cr, stretch, 1.0);
    cairo_move_to(cr, 0, 0);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);
    pango_font_description_free(fd);
    g_object_unref(layout);
}

static void paint(cairo_t *cr, const pmd85_art *art, int n, const GdkRGBA *fg)
{
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    for (int i = 0; i < n; i++) {
        const pmd85_art *a = &art[i];
        switch (a->op) {
        case PMD85_ART_RECT:
            rounded(cr, a->x, a->y, a->w, a->h, a->r);
            fill_stroke(cr, a, fg);
            break;
        case PMD85_ART_CIRCLE:
            cairo_new_sub_path(cr);
            cairo_arc(cr, a->x, a->y, a->w, 0, 2 * G_PI);
            fill_stroke(cr, a, fg);
            break;
        case PMD85_ART_POLY:
        case PMD85_ART_LINE:
            if (!a->npts) break;
            cairo_move_to(cr, a->pts[0], a->pts[1]);
            for (int k = 1; k < a->npts; k++)
                cairo_line_to(cr, a->pts[2 * k], a->pts[2 * k + 1]);
            if (a->op == PMD85_ART_POLY) {
                cairo_close_path(cr);
                fill_stroke(cr, a, fg);
            } else {
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                if (set_colour(cr, a->stroke, fg)) {
                    cairo_set_line_width(cr, a->lw);
                    cairo_stroke(cr);
                }
                cairo_new_path(cr);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
            }
            break;
        case PMD85_ART_TEXT:
            paint_text(cr, a, fg);
            break;
        }
    }
}

static void draw_scene(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    static pmd85_art art[PMD85_ART_MAX];
    const int scene = GPOINTER_TO_INT(data);
    Ctl *c = g_ctl;
    GdkRGBA fg;
    int n;
    (void)w; (void)h;
    if (!c) return;
    gtk_widget_get_color(GTK_WIDGET(area), &fg);
    n = pmd85_controls_art(scene, &c->st, scene == PMD85_SCENE_KEYBOARD ? &c->kview : &c->view,
                           art, PMD85_ART_MAX);
    cairo_scale(cr, SCALE, SCALE);
    paint(cr, art, n, &fg);
}

static void scene_size(GtkWidget *area, int scene, int model)
{
    float w, h;
    pmd85_controls_size(scene, model, &w, &h);
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), (int)ceil(w * SCALE));
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), (int)ceil(h * SCALE));
}

/* ---- Map mode -------------------------------------------------------------------- */

static void update_hint(Ctl *c)
{
    char msg[160];
    if (c->view.map == 0) {
        gtk_label_set_text(GTK_LABEL(c->hint),
                           "Drag a stick, click fire or a key; Shift, then RST resets. Right click on a joystick fires.");
    } else if (c->view.map == 1) {
        gtk_label_set_text(GTK_LABEL(c->hint),
                           "Map: click a direction of a stick, or a fire button.");
    } else {
        g_snprintf(msg, sizeof msg, "%s: press a key or a gamepad button (Esc goes back)",
                   pmd85_target_name(c->view.map_target));
        gtk_label_set_text(GTK_LABEL(c->hint), msg);
    }
    gtk_widget_set_sensitive(c->clear_button, c->view.map == 2);
    c->dirty[0] = TRUE;
}

static void map_set(Ctl *c, int state, int target)
{
    if (state == 2) {
        c->view.map_target = target;
        pmd85session_gamepad_capture_begin(c->session);
    } else {
        pmd85session_gamepad_capture_cancel(c->session);
    }
    c->view.map = state;
    if (state == 0 && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->map_button)))
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c->map_button), FALSE);
    update_hint(c);
}

static void toast(Ctl *c, const char *msg)
{
    AdwToast *t = adw_toast_new(msg);
    adw_toast_set_use_markup(t, FALSE);
    adw_toast_set_timeout(t, 3);
    adw_toast_overlay_add_toast(c->toasts, t);
}

static void bound(Ctl *c, const char *what, const char *stolen)
{
    char msg[200];
    if (stolen && stolen[0])
        g_snprintf(msg, sizeof msg, "%s \xe2\x86\x92 %s (taken from %s)", what,
                   pmd85_target_name(c->view.map_target), stolen);
    else
        g_snprintf(msg, sizeof msg, "%s \xe2\x86\x92 %s", what,
                   pmd85_target_name(c->view.map_target));
    toast(c, msg);
    map_set(c, 1, -1);      /* armed again for the next one */
}

static void on_map_toggled(GtkToggleButton *b, gpointer data)
{
    Ctl *c = data;
    if (gtk_toggle_button_get_active(b)) {
        if (c->view.map == 0) map_set(c, 1, -1);
    } else if (c->view.map) {
        map_set(c, 0, -1);
    }
}

static void on_clear(GtkButton *b, gpointer data)
{
    Ctl *c = data;
    (void)b;
    if (c->view.map != 2) return;
    pmd85session_binding_clear(c->session, c->view.map_target);
    toast(c, "Cleared");
    map_set(c, 1, -1);
}

static void on_defaults(GtkButton *b, gpointer data)
{
    Ctl *c = data;
    (void)b;
    pmd85session_bindings_reset(c->session);
    toast(c, "Every binding is back to its default");
    if (c->view.map == 2) map_set(c, 1, -1);
}

/* ---- the mouse on the joysticks ------------------------------------------------------ */

static void ptr_apply(Ctl *c, int port)
{
    pmd85session_set_joystick(c->session, port, c->ptr[port]);
}

static void let_go(Ctl *c)
{
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        if (c->ptr[p]) {
            c->ptr[p] = 0;
            ptr_apply(c, p);
        }
    }
    c->drag_port = -1;
    c->fire_port[0] = c->fire_port[1] = -1;
    if (c->key_held >= 0) {
        pmd85session_keyboard_press(c->session, c->key_held, 0);
        c->key_held = -1;
    }
    pmd85session_keyboard_release(c->session);
}

/* Fire is held while either button holds it on that K20. */
static void fire_apply(Ctl *c, int port)
{
    const unsigned f = (c->fire_port[0] == port || c->fire_port[1] == port)
        ? PMD85SESSION_JOY_FIRE : 0;
    c->ptr[port] = (c->ptr[port] & ~(unsigned)PMD85SESSION_JOY_FIRE) | f;
    ptr_apply(c, port);
}

/* which: 0 the primary button (or a touch), 1 the secondary. */
static gboolean joys_press(Ctl *c, int which, double x, double y)
{
    pmd85_hit h;
    pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, c->st.model, (float)(x / SCALE),
                       (float)(y / SCALE), &h);
    if (h.kind == PMD85_HIT_NONE || !((c->st.joysticks >> h.port) & 1)) return FALSE;
    if (c->view.map) {
        int t = -1;
        if (h.kind == PMD85_HIT_STICK)
            t = pmd85_stick_target(h.port, (float)(x / SCALE - h.cx), (float)(y / SCALE - h.cy), h.r);
        else if (h.kind == PMD85_HIT_FIRE)
            t = PMD85_TARGET_JOY(h.port, PMD85_ACT_FIRE);
        if (t >= 0) map_set(c, 2, t);
        return TRUE;
    }
    if (which == 1 || h.kind == PMD85_HIT_FIRE) {
        if (c->fire_port[which] < 0) {
            c->fire_port[which] = h.port;
            fire_apply(c, h.port);
        }
    } else if (h.kind == PMD85_HIT_STICK && c->drag_port < 0) {
        c->drag_port = h.port;
        c->drag_cx = h.cx;
        c->drag_cy = h.cy;
        c->drag_r = h.r;
        c->ptr[h.port] = (c->ptr[h.port] & PMD85SESSION_JOY_FIRE) |
            pmd85_stick_from_vector((float)(x / SCALE - h.cx), (float)(y / SCALE - h.cy), h.r);
        ptr_apply(c, h.port);
    }
    return TRUE;
}

static void joys_drag(Ctl *c, double x, double y)
{
    if (c->drag_port < 0) return;
    c->ptr[c->drag_port] = (c->ptr[c->drag_port] & PMD85SESSION_JOY_FIRE) |
        pmd85_stick_from_vector((float)(x / SCALE - c->drag_cx),
                                (float)(y / SCALE - c->drag_cy), (float)c->drag_r);
    ptr_apply(c, c->drag_port);
}

static void joys_release(Ctl *c, int which)
{
    if (which == 0 && c->drag_port >= 0) {
        c->ptr[c->drag_port] &= PMD85SESSION_JOY_FIRE;
        ptr_apply(c, c->drag_port);
        c->drag_port = -1;
    }
    if (c->fire_port[which] >= 0) {
        const int p = c->fire_port[which];
        c->fire_port[which] = -1;
        fire_apply(c, p);
    }
}

/* An event's position in the area's own coordinates. */
static gboolean area_point(GtkWidget *area, GdkEvent *ev, double *x, double *y)
{
    GtkNative *native = gtk_widget_get_native(area);
    double ex, ey, sx, sy;
    graphene_point_t p;
    if (!native || !gdk_event_get_position(ev, &ex, &ey)) return FALSE;
    gtk_native_get_surface_transform(native, &sx, &sy);
    if (!gtk_widget_compute_point(GTK_WIDGET(native), area,
                                  &GRAPHENE_POINT_INIT((float)(ex - sx), (float)(ey - sy)), &p))
        return FALSE;
    *x = p.x;
    *y = p.y;
    return TRUE;
}

static gboolean joys_event(GtkEventControllerLegacy *l, GdkEvent *ev, gpointer data)
{
    Ctl *c = data;
    GtkWidget *area = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(l));
    double x, y;
    switch (gdk_event_get_event_type(ev)) {
    case GDK_BUTTON_PRESS:
        return area_point(area, ev, &x, &y) &&
               joys_press(c, gdk_button_event_get_button(ev) == GDK_BUTTON_SECONDARY, x, y);
    case GDK_TOUCH_BEGIN:
        return area_point(area, ev, &x, &y) && joys_press(c, 0, x, y);
    case GDK_MOTION_NOTIFY:
    case GDK_TOUCH_UPDATE:
        if (c->drag_port >= 0 && area_point(area, ev, &x, &y)) joys_drag(c, x, y);
        return FALSE;
    case GDK_BUTTON_RELEASE:
        joys_release(c, gdk_button_event_get_button(ev) == GDK_BUTTON_SECONDARY);
        return FALSE;
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
        joys_release(c, 0);
        return FALSE;
    case GDK_GRAB_BROKEN:
        joys_release(c, 0);
        joys_release(c, 1);
        return FALSE;
    default:
        return FALSE;
    }
}

static void joys_motion(GtkEventControllerMotion *m, double x, double y, gpointer data)
{
    Ctl *c = data;
    (void)m;
    pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, c->st.model, (float)(x / SCALE),
                       (float)(y / SCALE), &c->view.hover);
}

static void joys_leave(GtkEventControllerMotion *m, gpointer data)
{
    Ctl *c = data;
    (void)m;
    memset(&c->view.hover, 0, sizeof c->view.hover);
}

/* ---- the mouse on the keyboard ----------------------------------------------------------- */

static void kbd_begin(GtkGestureDrag *g, double x, double y, gpointer data)
{
    Ctl *c = data;
    pmd85_hit h;
    pmd85_controls_hit(PMD85_SCENE_KEYBOARD, c->st.model, (float)(x / SCALE),
                       (float)(y / SCALE), &h);
    if (c->view.map || (h.kind != PMD85_HIT_KEY && h.kind != PMD85_HIT_RESET)) {
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_DENIED);
        return;
    }
    c->key_held = h.key;
    if (pmd85session_keyboard_press(c->session, h.key, 1))   /* Shift + RST */
        g_action_group_activate_action(G_ACTION_GROUP(c->main), "reset", NULL);
}

static void kbd_end(GtkGestureDrag *g, double dx, double dy, gpointer data)
{
    Ctl *c = data;
    (void)g; (void)dx; (void)dy;
    if (c->key_held >= 0) {
        pmd85session_keyboard_press(c->session, c->key_held, 0);
        c->key_held = -1;
    }
}

static void kbd_motion(GtkEventControllerMotion *m, double x, double y, gpointer data)
{
    Ctl *c = data;
    (void)m;
    pmd85_controls_hit(PMD85_SCENE_KEYBOARD, c->st.model, (float)(x / SCALE),
                       (float)(y / SCALE), &c->kview.hover);
}

static void kbd_leave(GtkEventControllerMotion *m, gpointer data)
{
    Ctl *c = data;
    (void)m;
    memset(&c->kview.hover, 0, sizeof c->kview.hover);
}

/* ---- keys ---------------------------------------------------------------------------- */

static gboolean on_key(GtkEventControllerKey *k, guint keyval, guint keycode,
                       GdkModifierType state, gboolean down, Ctl *c)
{
    (void)k;
    if (c->swallow_keycode && keycode == c->swallow_keycode) {
        if (!down) c->swallow_keycode = 0;
        return TRUE;
    }
    if (c->view.map && down) {
        const unsigned usage = keycode >= 8 ? pmd85session_hid_from_evdev(keycode - 8) : 0;
        if (keyval == GDK_KEY_Escape) {
            map_set(c, c->view.map == 2 ? 1 : 0, -1);
            c->swallow_keycode = keycode;
            return TRUE;
        }
        if (c->view.map == 2) {
            char stolen[128], name[32];
            c->swallow_keycode = keycode;
            if (!pmd85session_key_bindable(usage)) {
                toast(c, "Alt and Super stay the shortcuts' keys: pick another");
                return TRUE;
            }
            pmd85session_binding_set_key(c->session, c->view.map_target, usage, stolen,
                                         sizeof stolen);
            pmd85session_key_name(usage, name, sizeof name);
            bound(c, name, stolen);
            return TRUE;
        }
    }
    return pmd85_window_key(c->main, keyval, keycode, state, down);
}

static gboolean on_key_pressed(GtkEventControllerKey *k, guint keyval, guint keycode,
                               GdkModifierType state, gpointer data)
{
    return on_key(k, keyval, keycode, state, TRUE, data);
}

static void on_key_released(GtkEventControllerKey *k, guint keyval, guint keycode,
                            GdkModifierType state, gpointer data)
{
    on_key(k, keyval, keycode, state, FALSE, data);
}

/* ---- the gamepads under the K20s ------------------------------------------------------- */

/* The drop-downs from the session's pads. A drop-down's list is replaced
 * only when the pads themselves changed: a new model under an open popover
 * (a pick being made) can wedge GTK, so a pick changes the selection only. */
static void sync_pads(Ctl *c)
{
    const int n = MIN(pmd85session_gamepad_count(c->session), MAX_PADS);
    char names[sizeof c->pad_names];
    gboolean relist;
    size_t used = 0;
    names[0] = '\0';
    for (int i = 0; i < n; i++) {
        char name[96];
        pmd85session_gamepad_name(c->session, i, name, sizeof name);
        used += (size_t)g_snprintf(names + used, sizeof names - used, "%s\n", name);
        if (used >= sizeof names) used = sizeof names - 1;
    }
    relist = n != c->npads_listed || strcmp(names, c->pad_names) != 0;
    c->syncing = TRUE;
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        int selected = 0;
        char note[160] = "";
        for (int i = 0; i < n; i++) {
            char name[96];
            pmd85session_gamepad_name(c->session, i, name, sizeof name);
            if (pmd85session_gamepad_assignment(c->session, i) == p) selected = i + 1;
            if (pmd85session_gamepad_effective_port(c->session, i) == p && !note[0])
                g_snprintf(note, sizeof note, "Driven by %s", name);
        }
        if (relist) {
            GtkStringList *list = gtk_string_list_new(NULL);
            gtk_string_list_append(list, "Automatic");
            for (int i = 0; i < n; i++) {
                char name[96];
                pmd85session_gamepad_name(c->session, i, name, sizeof name);
                gtk_string_list_append(list, name);
            }
            gtk_drop_down_set_model(GTK_DROP_DOWN(c->pad_drop[p]), G_LIST_MODEL(list));
            g_object_unref(list);
        }
        if (gtk_drop_down_get_selected(GTK_DROP_DOWN(c->pad_drop[p])) != (guint)selected)
            gtk_drop_down_set_selected(GTK_DROP_DOWN(c->pad_drop[p]), (guint)selected);
        gtk_label_set_text(GTK_LABEL(c->pad_note[p]),
                           note[0] ? note : n ? "No gamepad on it" : "No gamepad connected");
    }
    c->npads_listed = n;
    g_strlcpy(c->pad_names, names, sizeof c->pad_names);
    c->pad_gen = pmd85session_gamepad_generation(c->session);
    c->pad_resync = FALSE;
    c->syncing = FALSE;
}

static void on_pad_selected(GObject *o, GParamSpec *ps, gpointer data)
{
    Ctl *c = data;
    int port = -1;
    guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
    (void)ps;
    if (c->syncing) return;
    for (int p = 0; p < PMD85_JOYSTICKS; p++)
        if (GTK_WIDGET(o) == c->pad_drop[p]) port = p;
    if (port < 0) return;
    if (sel == 0) {
        /* Automatic: the pads put on this joystick go back to automatic */
        for (int i = 0; i < c->npads_listed; i++)
            if (pmd85session_gamepad_assignment(c->session, i) == port)
                pmd85session_gamepad_assign(c->session, i, -1);
    } else if ((int)sel - 1 < c->npads_listed) {
        pmd85session_gamepad_assign(c->session, (int)sel - 1, port);
    }
    /* the other drop-down (and this one's note) follow on the next tick, once
     * this one's popover is done with the pick */
    c->pad_resync = TRUE;
}

/* ---- the frame timer ------------------------------------------------------------------- */

static gboolean joys_changed(const pmd85_controls_state *a, const pmd85_controls_state *b)
{
    return memcmp(a->held, b->held, sizeof a->held) || a->joysticks != b->joysticks ||
           a->joystick_interface != b->joystick_interface || a->pmd32 != b->pmd32 ||
           memcmp(a->bind, b->bind, sizeof a->bind);
}

static gboolean tick(gpointer data)
{
    Ctl *c = data;
    int button;
    pmd85_controls_state st;

    pmd85session_controls_state(c->session, &st);
    if (st.model != c->st.model) {
        scene_size(c->kbd, PMD85_SCENE_KEYBOARD, st.model);
        c->dirty[1] = TRUE;
    }
    c->st = st;
    if (c->view.map == 2 && pmd85session_gamepad_capture_poll(c->session, &button)) {
        char stolen[128];
        pmd85session_binding_set_button(c->session, c->view.map_target, button, stolen,
                                        sizeof stolen);
        bound(c, pmd85_pad_button_name(button), stolen);
    }
    if (c->pad_resync || pmd85session_gamepad_generation(c->session) != c->pad_gen)
        sync_pads(c);
    /* repaint only what changed */
    if (c->dirty[0] || joys_changed(&st, &c->drawn_st[0]) ||
        memcmp(&c->view, &c->drawn_view[0], sizeof c->view)) {
        c->drawn_st[0] = st;
        c->drawn_view[0] = c->view;
        c->dirty[0] = FALSE;
        gtk_widget_queue_draw(c->joys);
    }
    if (gtk_widget_get_visible(c->kbd) &&
        (c->dirty[1] || memcmp(st.keys, c->drawn_st[1].keys, sizeof st.keys) ||
         st.leds != c->drawn_st[1].leds || st.running != c->drawn_st[1].running ||
         st.model != c->drawn_st[1].model ||
         memcmp(&c->kview, &c->drawn_view[1], sizeof c->kview))) {
        c->drawn_st[1] = st;
        c->drawn_view[1] = c->kview;
        c->dirty[1] = FALSE;
        gtk_widget_queue_draw(c->kbd);
    }
    return G_SOURCE_CONTINUE;
}

static void on_map_win(GtkWidget *w, gpointer data)
{
    Ctl *c = data;
    (void)w;
    if (!c->timer) c->timer = g_timeout_add(20, tick, c);
    c->dirty[0] = c->dirty[1] = TRUE;
    sync_pads(c);
}

static void on_unmap_win(GtkWidget *w, gpointer data)
{
    Ctl *c = data;
    (void)w;
    if (c->timer) {
        g_source_remove(c->timer);
        c->timer = 0;
    }
    let_go(c);
    if (c->view.map) map_set(c, 0, -1);
}

static void on_active(GObject *o, GParamSpec *ps, gpointer data)
{
    (void)ps;
    if (!gtk_window_is_active(GTK_WINDOW(o))) {
        Ctl *c = data;
        let_go(c);
        pmd85session_release_all(c->session);
    }
}

static gboolean on_close(GtkWindow *w, gpointer data)
{
    (void)data;
    gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
    return TRUE;
}

/* ---- the checks --------------------------------------------------------------------------- */

static void on_keyboard_toggled(GtkCheckButton *b, gpointer data)
{
    Ctl *c = data;
    const gboolean on = gtk_check_button_get_active(b);
    pmd85session_set_int(c->session, "controllers_keyboard", on ? 1 : 0);
    gtk_widget_set_visible(c->kbd, on);
    c->dirty[1] = TRUE;
}

static void on_bindings_toggled(GtkCheckButton *b, gpointer data)
{
    Ctl *c = data;
    const gboolean on = gtk_check_button_get_active(b);
    pmd85session_set_int(c->session, "controllers_show_bindings", on ? 1 : 0);
    c->view.show_bindings = on;
}

/* ---- building it ------------------------------------------------------------------------- */

static GtkWidget *drawing(Ctl *c, int scene)
{
    GtkWidget *area = gtk_drawing_area_new();
    GtkEventController *motion = gtk_event_controller_motion_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw_scene,
                                   GINT_TO_POINTER(scene), NULL);
    scene_size(area, scene, c->st.model);
    gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
    if (scene == PMD85_SCENE_KEYBOARD) {
        GtkGesture *drag = gtk_gesture_drag_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 0);   /* any button */
        g_signal_connect(drag, "drag-begin", G_CALLBACK(kbd_begin), c);
        g_signal_connect(drag, "drag-end", G_CALLBACK(kbd_end), c);
        gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(drag));
        g_signal_connect(motion, "motion", G_CALLBACK(kbd_motion), c);
        g_signal_connect(motion, "leave", G_CALLBACK(kbd_leave), c);
    } else {
        GtkEventController *raw = gtk_event_controller_legacy_new();
        g_signal_connect(raw, "event", G_CALLBACK(joys_event), c);
        gtk_widget_add_controller(area, raw);
        g_signal_connect(motion, "motion", G_CALLBACK(joys_motion), c);
        g_signal_connect(motion, "leave", G_CALLBACK(joys_leave), c);
    }
    gtk_widget_add_controller(area, motion);
    return area;
}

static Ctl *build(Pmd85Window *main, pmd85session *session)
{
    Ctl *c = g_new0(Ctl, 1);
    GtkWidget *toolbar, *header, *box, *pads, *row, *kbd_box;
    GtkEventController *keys;
    float jw;

    c->main = main;
    c->session = session;
    c->drag_port = -1;
    c->fire_port[0] = c->fire_port[1] = -1;
    c->key_held = -1;
    c->npads_listed = -1;            /* the first sync fills the drop-downs */
    pmd85session_controls_state(session, &c->st);
    c->view.show_bindings = pmd85session_get_int(session, "controllers_show_bindings", 0) > 0;

    c->win = GTK_WINDOW(adw_window_new());
    gtk_window_set_title(c->win, "Controllers");
    gtk_window_set_resizable(c->win, FALSE);
    gtk_window_set_transient_for(c->win, GTK_WINDOW(main));
    gtk_window_set_destroy_with_parent(c->win, TRUE);
    gtk_window_set_hide_on_close(c->win, TRUE);
    gtk_window_set_application(c->win, gtk_window_get_application(GTK_WINDOW(main)));

    toolbar = adw_toolbar_view_new();
    header = adw_header_bar_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);

    c->map_button = gtk_toggle_button_new_with_label("Map");
    gtk_widget_set_tooltip_text(c->map_button,
                                "Bind a key or a gamepad button to a joystick's direction or fire");
    g_signal_connect(c->map_button, "toggled", G_CALLBACK(on_map_toggled), c);
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), c->map_button);
    c->clear_button = gtk_button_new_with_label("Clear");
    gtk_widget_set_tooltip_text(c->clear_button, "Take the picked target's key and button away");
    g_signal_connect(c->clear_button, "clicked", G_CALLBACK(on_clear), c);
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), c->clear_button);
    {
        GtkWidget *defaults = gtk_button_new_with_label("Defaults");
        gtk_widget_set_tooltip_text(defaults, "Put every binding back");
        g_signal_connect(defaults, "clicked", G_CALLBACK(on_defaults), c);
        adw_header_bar_pack_end(ADW_HEADER_BAR(header), defaults);
    }

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 6);
    gtk_widget_set_margin_bottom(box, 12);

    c->joys = drawing(c, PMD85_SCENE_JOYSTICKS);
    gtk_box_append(GTK_BOX(box), c->joys);

    /* a gamepad picker under each K20, as wide as the K20's column */
    pmd85_controls_size(PMD85_SCENE_JOYSTICKS, c->st.model, &jw, NULL);
    pads = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_set_homogeneous(GTK_BOX(pads), TRUE);
    gtk_widget_set_size_request(pads, (int)ceil(jw * SCALE), -1);
    gtk_widget_set_halign(pads, GTK_ALIGN_CENTER);
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        c->pad_drop[p] = gtk_drop_down_new(NULL, NULL);
        gtk_widget_set_halign(c->pad_drop[p], GTK_ALIGN_CENTER);
        gtk_widget_set_focusable(c->pad_drop[p], FALSE);
        gtk_widget_set_tooltip_text(c->pad_drop[p], "The gamepad that drives this joystick");
        g_signal_connect(c->pad_drop[p], "notify::selected", G_CALLBACK(on_pad_selected), c);
        c->pad_note[p] = gtk_label_new("");
        gtk_label_set_ellipsize(GTK_LABEL(c->pad_note[p]), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(c->pad_note[p]), 24);
        gtk_widget_add_css_class(c->pad_note[p], "dim-label");
        gtk_widget_add_css_class(c->pad_note[p], "caption");
        gtk_box_append(GTK_BOX(col), c->pad_drop[p]);
        gtk_box_append(GTK_BOX(col), c->pad_note[p]);
        gtk_box_append(GTK_BOX(pads), col);
    }
    gtk_box_append(GTK_BOX(box), pads);

    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(row, 6);
    c->keyboard_check = gtk_check_button_new_with_label("Keyboard");
    c->bindings_check = gtk_check_button_new_with_label("Show bindings");
    gtk_widget_set_focusable(c->keyboard_check, FALSE);
    gtk_widget_set_focusable(c->bindings_check, FALSE);
    gtk_box_append(GTK_BOX(row), c->keyboard_check);
    gtk_box_append(GTK_BOX(row), c->bindings_check);
    gtk_box_append(GTK_BOX(box), row);

    c->hint = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(c->hint), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(c->hint), 48);
    gtk_label_set_justify(GTK_LABEL(c->hint), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(c->hint, "dim-label");
    gtk_box_append(GTK_BOX(box), c->hint);

    kbd_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(kbd_box, 6);
    c->kbd = drawing(c, PMD85_SCENE_KEYBOARD);
    gtk_box_append(GTK_BOX(kbd_box), c->kbd);
    gtk_box_append(GTK_BOX(box), kbd_box);

    gtk_check_button_set_active(GTK_CHECK_BUTTON(c->keyboard_check),
                                pmd85session_get_int(session, "controllers_keyboard", 0) > 0);
    gtk_widget_set_visible(c->kbd, gtk_check_button_get_active(GTK_CHECK_BUTTON(c->keyboard_check)));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(c->bindings_check), c->view.show_bindings);
    g_signal_connect(c->keyboard_check, "toggled", G_CALLBACK(on_keyboard_toggled), c);
    g_signal_connect(c->bindings_check, "toggled", G_CALLBACK(on_bindings_toggled), c);

    c->toasts = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
    adw_toast_overlay_set_child(c->toasts, box);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), GTK_WIDGET(c->toasts));
    adw_window_set_content(ADW_WINDOW(c->win), toolbar);

    keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), c);
    g_signal_connect(keys, "key-released", G_CALLBACK(on_key_released), c);
    gtk_widget_add_controller(GTK_WIDGET(c->win), keys);

    g_signal_connect(c->win, "map", G_CALLBACK(on_map_win), c);
    g_signal_connect(c->win, "unmap", G_CALLBACK(on_unmap_win), c);
    g_signal_connect(c->win, "notify::is-active", G_CALLBACK(on_active), c);
    g_signal_connect(c->win, "close-request", G_CALLBACK(on_close), c);
    update_hint(c);
    return c;
}

static void on_destroy(GtkWidget *w, gpointer data)
{
    Ctl *c = data;
    (void)w;
    if (c->timer) g_source_remove(c->timer);
    if (g_ctl == c) g_ctl = NULL;
    g_free(c);
}

static void ensure(Pmd85Window *main, pmd85session *session)
{
    if (!g_ctl) {
        g_ctl = build(main, session);
        g_signal_connect(g_ctl->win, "destroy", G_CALLBACK(on_destroy), g_ctl);
    }
}

void pmd85_controllers_toggle(Pmd85Window *main, pmd85session *session)
{
    ensure(main, session);
    if (gtk_widget_get_visible(GTK_WIDGET(g_ctl->win)))
        gtk_widget_set_visible(GTK_WIDGET(g_ctl->win), FALSE);
    else
        gtk_window_present(g_ctl->win);
}

void pmd85_controllers_show(Pmd85Window *main, pmd85session *session)
{
    ensure(main, session);
    gtk_window_present(g_ctl->win);
}
