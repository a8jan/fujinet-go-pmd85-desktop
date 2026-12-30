/*
 * The Controllers window -- the PMD 85's controls as a player sees them:
 * the two Irisa K20 joysticks (the 4004/482's, GPIO A and B) and, below
 * them when the Keyboard check is on, the PMD 85's keyboard in its case.
 * Both are the core's pictures (pmd85controls.h): a display list painted
 * here with Direct2D (art_d2d.cpp), hit-tested by the core, so every
 * frontend shows the same thing.
 *
 * Mouse: a press on a K20's dome tilts the stick towards the pointer (eight
 * ways) and a drag follows it; the fire button answers on the front of the
 * case round it; the right button anywhere on a K20 fires. Each button holds
 * its own part, so the right button fires while the left one keeps the
 * stick over. A press on a key holds it; Shift and STOP latch for the next
 * key (the core does that: a mouse holds one key at a time); RST with Shift
 * is the machine's RESET, and lets go of a latched Shift when it comes up.
 * Losing the focus or hiding lets go of whatever the mouse holds.
 *
 * What the machine sees -- the joysticks from every source, the keyboard
 * matrix, the LEDs -- is polled every frame and painted, so the window is a
 * gamepad and keyboard tester as well.
 *
 * Under each K20, the gamepad that drives it (Automatic, or a pad put on
 * it: the same assignment as Preferences > Input).
 *
 * MAP MODE: Map arms it -- a click on a direction of a stick or on a fire
 * button picks the target, then the next key or gamepad button is bound to
 * it (the hint line names what it took that from). Escape backs out a step,
 * Clear takes the picked target's key and button away, Defaults puts every
 * binding back.
 *
 * Keys typed here go through the main window (pmd_app_key), so the PMD, the
 * Alt shortcuts and Alt+F9 (which hides this again) behave the same
 * whichever window has the focus -- except in Map mode, where the next key is
 * the binding.
 *
 * FIXED SIZE: the window changes size only with the Keyboard check and the
 * model. SINGLETON, hidden rather than destroyed; its timer runs only while
 * it is on screen.
 *
 * As the GNOME app's controllers_window.c, after
 * fujinet-go-atari800-desktop's Controllers window (Thomas Cherryhomes): its
 * shell, Map mode and pad pickers.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "controllers_window.h"

#include <commctrl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "art_d2d.h"

#define MAX_PADS 8
#define IDT_TICK 1
#define IDT_SAY 2

enum {
    IDC_MAP = 100, IDC_CLEAR, IDC_DEFAULTS, IDC_PAD1, IDC_PAD2, IDC_NOTE1, IDC_NOTE2,
    IDC_KEYBOARD, IDC_BINDINGS, IDC_HINT,
};

static struct {
    HWND win, owner, joys, kbd, map, clear, defaults, pad[PMD85_JOYSTICKS], note[PMD85_JOYSTICKS];
    HWND keyboard_check, bindings_check, hint;
    pmd85session *session;
    double scale;                     /* pixels per millimetre */

    pmd85_controls_state st, drawn_st[2];
    pmd85_controls_view view, kview, drawn_view[2];
    int dirty[2];

    /* what the mouse holds */
    unsigned ptr[PMD85_JOYSTICKS];
    int drag_port;
    double drag_cx, drag_cy, drag_r;
    int fire_port[2];
    int key_held;
    int tracking[2];                  /* WM_MOUSELEAVE asked for, per scene */

    unsigned swallow;                 /* the key Map took: scan code | extended << 8, + 1 */
    unsigned pad_gen;
    int npads_listed;
    int saying;                       /* a message is in the hint line */
} C;

/* ---- the scenes ---------------------------------------------------------------- */

static void scene_size(int scene, int model, int *w, int *h)
{
    float fw, fh;
    pmd85_controls_size(scene, model, &fw, &fh);
    *w = (int)ceil(fw * C.scale);
    *h = (int)ceil(fh * C.scale);
}

static int scene_of(HWND hwnd) { return hwnd == C.kbd ? PMD85_SCENE_KEYBOARD : PMD85_SCENE_JOYSTICKS; }

static void paint_scene(HWND hwnd, HDC dc)
{
    static pmd85_art art[PMD85_ART_MAX];
    const int scene = scene_of(hwnd);
    RECT rc;
    const int n = pmd85_controls_art(scene, &C.st, scene == PMD85_SCENE_KEYBOARD ? &C.kview : &C.view, art,
                                     PMD85_ART_MAX);
    GetClientRect(hwnd, &rc);
    pmd_art_paint(dc, &rc, art, n, C.scale, GetSysColor(COLOR_BTNFACE), GetSysColor(COLOR_WINDOWTEXT));
}

/* ---- the mouse on the joysticks ---------------------------------------------------- */

static void ptr_apply(int port)
{
    pmd85session_set_joystick(C.session, port, C.ptr[port]);
}

static void let_go(void)
{
    for (int p = 0; p < PMD85_JOYSTICKS; p++)
        if (C.ptr[p]) {
            C.ptr[p] = 0;
            ptr_apply(p);
        }
    C.drag_port = -1;
    C.fire_port[0] = C.fire_port[1] = -1;
    if (C.key_held >= 0) {
        pmd85session_keyboard_press(C.session, C.key_held, 0);
        C.key_held = -1;
    }
    pmd85session_keyboard_release(C.session);
}

/* Fire is held while either button holds it on that K20. */
static void fire_apply(int port)
{
    const unsigned f = (C.fire_port[0] == port || C.fire_port[1] == port) ? PMD85SESSION_JOY_FIRE : 0;
    C.ptr[port] = (C.ptr[port] & ~(unsigned)PMD85SESSION_JOY_FIRE) | f;
    ptr_apply(port);
}

static void update_hint(void);

static void map_set(int state, int target)
{
    if (state == 2) {
        C.view.map_target = target;
        pmd85session_gamepad_capture_begin(C.session);
    } else {
        pmd85session_gamepad_capture_cancel(C.session);
    }
    C.view.map = state;
    SendMessageW(C.map, BM_SETCHECK, state ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(C.clear, state == 2);
    C.saying = 0;   /* a pending message gives way */
    KillTimer(C.win, IDT_SAY);
    update_hint();
    C.dirty[0] = 1;
}

/* which: 0 the primary button, 1 the secondary. */
static void joys_press(int which, int px, int py)
{
    const float x = (float)(px / C.scale), y = (float)(py / C.scale);
    pmd85_hit h;
    pmd85_controls_hit(PMD85_SCENE_JOYSTICKS, C.st.model, x, y, &h);
    if (h.kind == PMD85_HIT_NONE || !((C.st.joysticks >> h.port) & 1))
        return;
    if (C.view.map) {
        int t = -1;
        if (h.kind == PMD85_HIT_STICK)
            t = pmd85_stick_target(h.port, x - h.cx, y - h.cy, h.r);
        else if (h.kind == PMD85_HIT_FIRE)
            t = PMD85_TARGET_JOY(h.port, PMD85_ACT_FIRE);
        if (t >= 0)
            map_set(2, t);
        return;
    }
    if (which == 1 || h.kind == PMD85_HIT_FIRE) {
        if (C.fire_port[which] < 0) {
            C.fire_port[which] = h.port;
            fire_apply(h.port);
        }
    } else if (h.kind == PMD85_HIT_STICK && C.drag_port < 0) {
        C.drag_port = h.port;
        C.drag_cx = h.cx;
        C.drag_cy = h.cy;
        C.drag_r = h.r;
        C.ptr[h.port] = (C.ptr[h.port] & PMD85SESSION_JOY_FIRE) |
                        pmd85_stick_from_vector(x - h.cx, y - h.cy, h.r);
        ptr_apply(h.port);
    }
}

static void joys_drag(int px, int py)
{
    if (C.drag_port < 0)
        return;
    C.ptr[C.drag_port] = (C.ptr[C.drag_port] & PMD85SESSION_JOY_FIRE) |
        pmd85_stick_from_vector((float)(px / C.scale - C.drag_cx), (float)(py / C.scale - C.drag_cy),
                                (float)C.drag_r);
    ptr_apply(C.drag_port);
}

static void joys_release(int which)
{
    if (which == 0 && C.drag_port >= 0) {
        C.ptr[C.drag_port] &= PMD85SESSION_JOY_FIRE;
        ptr_apply(C.drag_port);
        C.drag_port = -1;
    }
    if (C.fire_port[which] >= 0) {
        const int p = C.fire_port[which];
        C.fire_port[which] = -1;
        fire_apply(p);
    }
}

static void kbd_press(int px, int py)
{
    pmd85_hit h;
    pmd85_controls_hit(PMD85_SCENE_KEYBOARD, C.st.model, (float)(px / C.scale), (float)(py / C.scale), &h);
    if (C.view.map || C.key_held >= 0 || (h.kind != PMD85_HIT_KEY && h.kind != PMD85_HIT_RESET))
        return;
    C.key_held = h.key;
    if (pmd85session_keyboard_press(C.session, h.key, 1))   /* Shift + RST */
        pmd_app_reset();
}

static void kbd_release(void)
{
    if (C.key_held >= 0) {
        pmd85session_keyboard_press(C.session, C.key_held, 0);
        C.key_held = -1;
    }
}

static LRESULT CALLBACK scene_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    const int scene = scene_of(hwnd);
    const int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint_scene(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!C.tracking[scene]) {
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&t);
            C.tracking[scene] = 1;
        }
        pmd85_controls_hit(scene, C.st.model, (float)(x / C.scale), (float)(y / C.scale),
                           scene == PMD85_SCENE_KEYBOARD ? &C.kview.hover : &C.view.hover);
        if (scene == PMD85_SCENE_JOYSTICKS && (wp & MK_LBUTTON))
            joys_drag(x, y);
        return 0;
    case WM_MOUSELEAVE:
        C.tracking[scene] = 0;
        memset(scene == PMD85_SCENE_KEYBOARD ? &C.kview.hover : &C.view.hover, 0, sizeof(pmd85_hit));
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        /* Taking the capture again would send WM_CAPTURECHANGED to this
         * window, which lets go of what the other button holds. */
        if (GetCapture() != hwnd)
            SetCapture(hwnd);
        if (scene == PMD85_SCENE_KEYBOARD)
            kbd_press(x, y);
        else
            joys_press(msg == WM_RBUTTONDOWN, x, y);
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (scene == PMD85_SCENE_KEYBOARD) {
            if (!(wp & (MK_LBUTTON | MK_RBUTTON)))
                kbd_release();
        } else {
            joys_release(msg == WM_RBUTTONUP);
        }
        if (!(wp & (MK_LBUTTON | MK_RBUTTON)) && GetCapture() == hwnd)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        if ((HWND)lp == hwnd)   /* still ours */
            return 0;
        if (scene == PMD85_SCENE_KEYBOARD) {
            kbd_release();
        } else {
            joys_release(0);
            joys_release(1);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---- Map mode --------------------------------------------------------------------- */

static void update_hint(void)
{
    char msg[200];
    if (C.saying)
        return;
    if (C.view.map == 0)
        snprintf(msg, sizeof msg, "Drag a stick, click fire or a key; Shift, then RST resets. "
                                  "Right click on a joystick fires.");
    else if (C.view.map == 1)
        snprintf(msg, sizeof msg, "Map: click a direction of a stick, or a fire button.");
    else
        snprintf(msg, sizeof msg, "%s: press a key or a gamepad button (Esc goes back)",
                 pmd85_target_name(C.view.map_target));
    SetWindowTextW(C.hint, pmd_w(msg));
}

static void say(const char *msg)
{
    C.saying = 1;
    SetWindowTextW(C.hint, pmd_w(msg));
    SetTimer(C.win, IDT_SAY, 3000, NULL);
}

static void bound(const char *what, const char *stolen)
{
    char msg[300];
    if (stolen && stolen[0])
        snprintf(msg, sizeof msg, "%s \xe2\x86\x92 %s (taken from %s)", what, pmd85_target_name(C.view.map_target),
                 stolen);
    else
        snprintf(msg, sizeof msg, "%s \xe2\x86\x92 %s", what, pmd85_target_name(C.view.map_target));
    map_set(1, -1);   /* armed again for the next one */
    say(msg);
}

/* ---- keys -------------------------------------------------------------------------- */

int pmd_controllers_pretranslate(MSG *msg)
{
    const UINT m = msg->message;
    const int down = m == WM_KEYDOWN || m == WM_SYSKEYDOWN;
    unsigned code;
    if (!C.win || !IsWindowVisible(C.win) || (msg->hwnd != C.win && !IsChild(C.win, msg->hwnd)) ||
        (m != WM_KEYDOWN && m != WM_SYSKEYDOWN && m != WM_KEYUP && m != WM_SYSKEYUP))
        return 0;
    code = (unsigned)(((msg->lParam >> 16) & 0xff) | (((msg->lParam >> 24) & 1) << 8)) + 1u;
    if (C.swallow && code == C.swallow) {
        if (!down)
            C.swallow = 0;
        return 1;
    }
    if (C.view.map && down && !(msg->lParam & (1 << 30))) {
        if (msg->wParam == VK_ESCAPE) {
            map_set(C.view.map == 2 ? 1 : 0, -1);
            C.swallow = code;
            return 1;
        }
        if (C.view.map == 2) {
            const uint32_t usage = pmd85session_hid_from_win_scancode((unsigned)((msg->lParam >> 16) & 0xff),
                                                                      (int)((msg->lParam >> 24) & 1));
            char stolen[128], name[32];
            C.swallow = code;
            if (!usage) {
                say("That key can't be bound: pick another");
                return 1;
            }
            if (!pmd85session_key_bindable(usage)) {
                say("Alt and the Windows key stay the shortcuts' keys: pick another");
                return 1;
            }
            pmd85session_binding_set_key(C.session, C.view.map_target, usage, stolen, sizeof stolen);
            pmd85session_key_name(usage, name, sizeof name);
            bound(name, stolen);
            return 1;
        }
    }
    return pmd_app_key(m, msg->wParam, msg->lParam);
}

/* ---- the gamepads under the K20s ----------------------------------------------------- */

static void sync_pads(void)
{
    const int n = pmd85session_gamepad_count(C.session) < MAX_PADS ? pmd85session_gamepad_count(C.session)
                                                                    : MAX_PADS;
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        int selected = 0;
        char note[160] = "";
        SendMessageW(C.pad[p], CB_RESETCONTENT, 0, 0);
        SendMessageW(C.pad[p], CB_ADDSTRING, 0, (LPARAM)L"Automatic");
        for (int i = 0; i < n; i++) {
            char name[96];
            pmd85session_gamepad_name(C.session, i, name, sizeof name);
            SendMessageW(C.pad[p], CB_ADDSTRING, 0, (LPARAM)pmd_w(name));
            if (pmd85session_gamepad_assignment(C.session, i) == p)
                selected = i + 1;
            if (pmd85session_gamepad_effective_port(C.session, i) == p && !note[0])
                snprintf(note, sizeof note, "Driven by %s", name);
        }
        SendMessageW(C.pad[p], CB_SETCURSEL, (WPARAM)selected, 0);
        SetWindowTextW(C.note[p], pmd_w(note[0] ? note : n ? "No gamepad on it" : "No gamepad connected"));
    }
    C.npads_listed = n;
    C.pad_gen = pmd85session_gamepad_generation(C.session);
}

static void pad_chosen(int port)
{
    const int sel = (int)SendMessageW(C.pad[port], CB_GETCURSEL, 0, 0);
    if (sel == 0) {
        /* Automatic: the pads put on this joystick go back to automatic */
        for (int i = 0; i < C.npads_listed; i++)
            if (pmd85session_gamepad_assignment(C.session, i) == port)
                pmd85session_gamepad_assign(C.session, i, -1);
    } else if (sel - 1 < C.npads_listed) {
        pmd85session_gamepad_assign(C.session, sel - 1, port);
    }
    sync_pads();
}

/* ---- layout ---------------------------------------------------------------------------- */

static void layout(void)
{
    const int m = S(12), gap = S(6), bh = S(26);
    int jw, jh, kw, kh, w, y = m;
    const int kbd = IsWindowVisible(C.kbd) || SendMessageW(C.keyboard_check, BM_GETCHECK, 0, 0) == BST_CHECKED;
    RECT win;

    scene_size(PMD85_SCENE_JOYSTICKS, C.st.model, &jw, &jh);
    scene_size(PMD85_SCENE_KEYBOARD, C.st.model, &kw, &kh);
    w = jw;
    if (kbd && kw > w) w = kw;
    if (w < S(380)) w = S(380);

    MoveWindow(C.map, m, y, S(70), bh, TRUE);
    MoveWindow(C.clear, m + S(76), y, S(70), bh, TRUE);
    MoveWindow(C.defaults, m + w - S(80), y, S(80), bh, TRUE);
    y += bh + gap;
    MoveWindow(C.joys, m + (w - jw) / 2, y, jw, jh, TRUE);
    y += jh + S(2);
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        const int col = jw / 2, x = m + (w - jw) / 2 + p * col;
        MoveWindow(C.pad[p], x + (col - S(150)) / 2, y, S(150), S(200), TRUE);
        MoveWindow(C.note[p], x, y + S(28), col, S(18), TRUE);
    }
    y += S(28) + S(18) + gap;
    MoveWindow(C.keyboard_check, m + w / 2 - S(150), y, S(110), S(20), TRUE);
    MoveWindow(C.bindings_check, m + w / 2 - S(20), y, S(150), S(20), TRUE);
    y += S(22);
    MoveWindow(C.hint, m, y, w, S(34), TRUE);
    y += S(34) + gap;
    MoveWindow(C.kbd, m + (w - kw) / 2, y, kw, kh, TRUE);
    if (kbd)
        y += kh + gap;
    y += m - gap;

    SetRect(&win, 0, 0, w + 2 * m, y);
    AdjustWindowRectEx(&win, (DWORD)GetWindowLongPtrW(C.win, GWL_STYLE), FALSE,
                       (DWORD)GetWindowLongPtrW(C.win, GWL_EXSTYLE));
    SetWindowPos(C.win, NULL, 0, 0, win.right - win.left, win.bottom - win.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* ---- the frame timer --------------------------------------------------------------------- */

static int joys_changed(const pmd85_controls_state *a, const pmd85_controls_state *b)
{
    return memcmp(a->held, b->held, sizeof a->held) || a->joysticks != b->joysticks ||
           a->joystick_interface != b->joystick_interface || a->pmd32 != b->pmd32 ||
           memcmp(a->bind, b->bind, sizeof a->bind);
}

static void tick(void)
{
    pmd85_controls_state st;
    int button;
    pmd85session_controls_state(C.session, &st);
    if (st.model != C.st.model) {
        C.st = st;
        layout();
        C.dirty[1] = 1;
    }
    C.st = st;
    if (C.view.map == 2 && pmd85session_gamepad_capture_poll(C.session, &button)) {
        char stolen[128];
        pmd85session_binding_set_button(C.session, C.view.map_target, button, stolen, sizeof stolen);
        bound(pmd85_pad_button_name(button), stolen);
    }
    if (pmd85session_gamepad_generation(C.session) != C.pad_gen)
        sync_pads();
    /* repaint only what changed */
    if (C.dirty[0] || joys_changed(&st, &C.drawn_st[0]) || memcmp(&C.view, &C.drawn_view[0], sizeof C.view)) {
        C.drawn_st[0] = st;
        C.drawn_view[0] = C.view;
        C.dirty[0] = 0;
        InvalidateRect(C.joys, NULL, FALSE);
    }
    if (IsWindowVisible(C.kbd) &&
        (C.dirty[1] || memcmp(st.keys, C.drawn_st[1].keys, sizeof st.keys) || st.leds != C.drawn_st[1].leds ||
         st.running != C.drawn_st[1].running || st.model != C.drawn_st[1].model ||
         memcmp(&C.kview, &C.drawn_view[1], sizeof C.kview))) {
        C.drawn_st[1] = st;
        C.drawn_view[1] = C.kview;
        C.dirty[1] = 0;
        InvalidateRect(C.kbd, NULL, FALSE);
    }
}

static LRESULT CALLBACK ctl_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_MAP:
            if (SendMessageW(C.map, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                if (C.view.map == 0) map_set(1, -1);
            } else if (C.view.map) {
                map_set(0, -1);
            }
            break;
        case IDC_CLEAR:
            if (C.view.map == 2) {
                pmd85session_binding_clear(C.session, C.view.map_target);
                map_set(1, -1);
                say("Cleared");
            }
            break;
        case IDC_DEFAULTS:
            pmd85session_bindings_reset(C.session);
            if (C.view.map == 2) map_set(1, -1);
            say("Every binding is back to its default");
            break;
        case IDC_PAD1:
        case IDC_PAD2:
            if (HIWORD(wp) == CBN_SELCHANGE)
                pad_chosen(LOWORD(wp) - IDC_PAD1);
            break;
        case IDC_KEYBOARD: {
            const int on = SendMessageW(C.keyboard_check, BM_GETCHECK, 0, 0) == BST_CHECKED;
            pmd85session_set_int(C.session, "controllers_keyboard", on);
            ShowWindow(C.kbd, on ? SW_SHOW : SW_HIDE);
            layout();
            C.dirty[1] = 1;
            break;
        }
        case IDC_BINDINGS: {
            const int on = SendMessageW(C.bindings_check, BM_GETCHECK, 0, 0) == BST_CHECKED;
            pmd85session_set_int(C.session, "controllers_show_bindings", on);
            C.view.show_bindings = on;
            break;
        }
        }
        /* the keys stay the window's, not the control's */
        if (HIWORD(wp) == BN_CLICKED)
            SetFocus(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == C.hint || (HWND)lp == C.note[0] || (HWND)lp == C.note[1]) {
            SetTextColor((HDC)wp, GetSysColor(COLOR_GRAYTEXT));
            SetBkColor((HDC)wp, GetSysColor(COLOR_BTNFACE));
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    case WM_TIMER:
        if (wp == IDT_SAY) {
            KillTimer(hwnd, IDT_SAY);
            C.saying = 0;
            update_hint();
        } else {
            tick();
        }
        return 0;
    case WM_SHOWWINDOW:
        if (wp) {
            SetTimer(hwnd, IDT_TICK, 20, NULL);
            C.dirty[0] = C.dirty[1] = 1;
            sync_pads();
        } else {
            KillTimer(hwnd, IDT_TICK);
            let_go();
            if (C.view.map) map_set(0, -1);
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            let_go();
            pmd85session_release_all(C.session);
        }
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_KEYMENU && lp != ' ')
            return 0;   /* F10 and a lone Alt are the PMD's */
        break;
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND make(const wchar_t *cls, const wchar_t *text, DWORD style, int id)
{
    HWND w = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, C.win,
                             (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(w, WM_SETFONT, (WPARAM)pmd_ui_font(), FALSE);
    return w;
}

static void build(HWND owner, pmd85session *session)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = ctl_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    wc.lpszClassName = L"Pmd85Controllers";
    RegisterClassW(&wc);
    wc.lpfnWndProc = scene_proc;
    wc.hbrBackground = NULL;
    wc.hIcon = NULL;
    wc.lpszClassName = L"Pmd85ControllersScene";
    RegisterClassW(&wc);

    memset(&C, 0, sizeof C);
    C.session = session;
    C.owner = owner;
    C.scale = PMD85_ART_SCALE * S(96) / 96.0;
    C.drag_port = -1;
    C.fire_port[0] = C.fire_port[1] = -1;
    C.key_held = -1;
    C.dirty[0] = C.dirty[1] = 1;
    pmd85session_controls_state(session, &C.st);
    C.view.show_bindings = pmd85session_get_int(session, "controllers_show_bindings", 0) > 0;

    C.win = CreateWindowExW(0, L"Pmd85Controllers", L"Controllers", WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                            CW_USEDEFAULT, CW_USEDEFAULT, S(500), S(600), owner, NULL, inst, NULL);
    C.map = make(L"BUTTON", L"Map", BS_AUTOCHECKBOX | BS_PUSHLIKE, IDC_MAP);
    C.clear = make(L"BUTTON", L"Clear", BS_PUSHBUTTON, IDC_CLEAR);
    C.defaults = make(L"BUTTON", L"Defaults", BS_PUSHBUTTON, IDC_DEFAULTS);
    EnableWindow(C.clear, FALSE);
    C.joys = make(L"Pmd85ControllersScene", NULL, 0, 0);
    for (int p = 0; p < PMD85_JOYSTICKS; p++) {
        C.pad[p] = make(L"COMBOBOX", NULL, CBS_DROPDOWNLIST | WS_VSCROLL, IDC_PAD1 + p);
        C.note[p] = make(L"STATIC", L"", SS_CENTER | SS_NOPREFIX | SS_ENDELLIPSIS, IDC_NOTE1 + p);
    }
    C.keyboard_check = make(L"BUTTON", L"Keyboard", BS_AUTOCHECKBOX, IDC_KEYBOARD);
    C.bindings_check = make(L"BUTTON", L"Show bindings", BS_AUTOCHECKBOX, IDC_BINDINGS);
    C.hint = make(L"STATIC", L"", SS_CENTER | SS_NOPREFIX, IDC_HINT);
    C.kbd = make(L"Pmd85ControllersScene", NULL, 0, 0);

    SendMessageW(C.keyboard_check, BM_SETCHECK,
                 pmd85session_get_int(session, "controllers_keyboard", 0) > 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(C.bindings_check, BM_SETCHECK, C.view.show_bindings ? BST_CHECKED : BST_UNCHECKED, 0);
    ShowWindow(C.kbd, SendMessageW(C.keyboard_check, BM_GETCHECK, 0, 0) == BST_CHECKED ? SW_SHOW : SW_HIDE);
    update_hint();
    layout();
}

void pmd_controllers_toggle(HWND owner, pmd85session *session)
{
    if (!C.win)
        build(owner, session);
    if (IsWindowVisible(C.win)) {
        ShowWindow(C.win, SW_HIDE);
        SetForegroundWindow(owner);
        return;
    }
    ShowWindow(C.win, SW_SHOW);
    SetForegroundWindow(C.win);
    SetFocus(C.win);
}

void pmd_controllers_show(HWND owner, pmd85session *session)
{
    if (!C.win)
        build(owner, session);
    ShowWindow(C.win, SW_SHOW);
    SetForegroundWindow(C.win);
    SetFocus(C.win);
}

void pmd_controllers_refresh(void)
{
    if (C.win && IsWindowVisible(C.win)) {
        let_go();
        C.dirty[0] = C.dirty[1] = 1;
    }
}
