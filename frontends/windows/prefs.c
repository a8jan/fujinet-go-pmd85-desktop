/*
 * The Preferences window: the Machine, Video, Audio, Input and FujiNet pages
 * of the GNOME app's (frontends/gnome/prefs.c), as tabs. Values persist
 * through the shared settings store, so every frontend sees the same
 * configuration. Three kinds of option, by when they take effect:
 *
 *   at once    how the picture is drawn (aspect, scaling), the colours and the
 *              monitor, the sound on/off and its levels, the key mode;
 *   machine    model, ROM module, peripherals -- the machine is rebuilt and
 *              cold-started at once (FujiNet stays up, the link reconnects);
 *   session    the FujiNet choices decide what the session starts, so they
 *              apply when the window closes, by restarting it.
 *
 * Each page is a child window laid out top to bottom by the small builder
 * below (a title, an option, its note under it, in the system's message
 * font), and the window is as tall as the tallest page.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "prefs.h"

#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "resource.h"
#include "controllers/controllers_window.h"

enum {
    IDC_TABS = 900,
    IDC_MODEL = 1000, IDC_MODULE, IDC_MODULE_CHOOSE, IDC_MODULE_FILE, IDC_RAM256, IDC_COMPAT,
    IDC_PMD32, IDC_TFLASH, IDC_TSOUND,
    IDC_SIGNAL = 1100, IDC_MONITOR, IDC_ASPECT, IDC_SCALING,
    IDC_SOUND = 1200, IDC_BEEPER, IDC_BEEPER_VALUE, IDC_MIF, IDC_MIFLEVEL, IDC_MIFLEVEL_VALUE,
    IDC_KEYMODE = 1300, IDC_ZY, IDC_NUMPAD, IDC_JOY, IDC_ANALOG, IDC_MOUSE, IDC_HIDEPTR,
    IDC_PAD_LIST, IDC_PAD_PLAYS, IDC_OPEN_CONTROLLERS, IDC_RESET_CONTROLS,
    IDC_FN_ENABLE = 1400, IDC_FN_EXT, IDC_FN_ADDR, IDC_FN_ADDR_NOTE, IDC_WEBUI, IDC_WEB_STATE, IDC_SDFOLDER,
    IDC_INFO = 1998,   /* every (i): its tooltip is the whole hint */
    IDC_NOTE = 1999,   /* every note: greyed */
};
#define NPAGES 5
#define IDT_PADS 1

static HWND g_win, g_tabs, g_pages[NPAGES], g_tips;
static HICON g_info_icon;
static pmd85session *g_session;
static int g_session_dirty, g_pad_gen, g_filling;

/* ---- the builder --------------------------------------------------------------- */

typedef struct {
    HWND page;
    int y, w;
} Builder;

static int text_height(const char *text, int width, HFONT font)
{
    HDC dc = GetDC(g_win);
    HGDIOBJ old = SelectObject(dc, font);
    RECT r = { 0, 0, width, 0 };
    DrawTextW(dc, pmd_w(text), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(g_win, dc);
    return r.bottom - r.top;
}

static HWND child(Builder *b, const wchar_t *cls, const char *text, DWORD style, int id, int x, int y, int w,
                  int h, HFONT font)
{
    HWND c = CreateWindowExW(0, cls, pmd_w(text), WS_CHILD | WS_VISIBLE | style, x, y, w, h, b->page,
                             (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, FALSE);
    return c;
}

#define INFO_W S(22)   /* an (i) and the gap before it */

/* An (i) at the right end of the line at y: its tooltip is the whole of a
 * hint cut short. SS_NOTIFY, or the static is see-through to the mouse and
 * the tooltip never shows. */
static void info_icon(Builder *b, int y, const char *text)
{
    TOOLINFOW ti;
    HWND icon;
    if (!g_info_icon)
        LoadIconWithScaleDown(NULL, (PCWSTR)IDI_INFORMATION, S(16), S(16), &g_info_icon);
    icon = child(b, L"STATIC", "", SS_ICON | SS_REALSIZEIMAGE | SS_NOTIFY, IDC_INFO, b->w - S(16), y,
                 S(16), S(16), pmd_ui_font());
    SendMessageW(icon, STM_SETICON, (WPARAM)g_info_icon, 0);
    memset(&ti, 0, sizeof ti);
    ti.cbSize = sizeof ti;
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = b->page;
    ti.uId = (UINT_PTR)icon;
    ti.lpszText = (LPWSTR)pmd_w(text);
    SendMessageW(g_tips, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

/* a greyed, wrapped line under an option; info: the whole of it behind an (i) */
static void note_info(Builder *b, const char *text, int indent, const char *info)
{
    int h, w;
    if (!text || !*text)
        return;
    w = b->w - indent - (info ? INFO_W : 0);
    h = text_height(text, w, pmd_ui_font());
    child(b, L"STATIC", text, SS_LEFT | SS_NOPREFIX, IDC_NOTE, indent, b->y, w, h, pmd_ui_font());
    if (info)
        info_icon(b, b->y, info);
    b->y += h + S(6);
}

static void note(Builder *b, const char *text, int indent)
{
    note_info(b, text, indent, NULL);
}

static void group_info(Builder *b, const char *title, const char *desc, const char *info)
{
    if (b->y > S(10))
        b->y += S(8);
    child(b, L"STATIC", title, SS_LEFT | SS_NOPREFIX, -1, 0, b->y, b->w, S(18), pmd_bold_font());
    b->y += S(22);
    if (desc && *desc) {
        const int w = b->w - (info ? INFO_W : 0);
        const int h = text_height(desc, w, pmd_ui_font());
        child(b, L"STATIC", desc, SS_LEFT | SS_NOPREFIX, -1, 0, b->y, w, h, pmd_ui_font());
        if (info)
            info_icon(b, b->y, info);
        b->y += h + S(8);
    }
}

static void group(Builder *b, const char *title, const char *desc)
{
    group_info(b, title, desc, NULL);
}

/* push buttons side by side, from the left; their note under them */
static void buttons(Builder *b, const int *ids, const char *const *labels, int n, const char *text)
{
    int x = 0;
    for (int i = 0; i < n; i++) {
        const int w = S(150);
        child(b, L"BUTTON", labels[i], BS_PUSHBUTTON | WS_TABSTOP, ids[i], x, b->y, w, S(26), pmd_ui_font());
        x += w + S(8);
    }
    b->y += S(32);
    note(b, text, 0);
}

static HWND check(Builder *b, int id, const char *title, const char *n, int on)
{
    HWND c = child(b, L"BUTTON", title, BS_AUTOCHECKBOX | WS_TABSTOP, id, 0, b->y, b->w, S(20), pmd_ui_font());
    SendMessageW(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    b->y += S(21);
    note(b, n, S(18));
    if (!n || !*n)
        b->y += S(4);
    return c;
}

#define LABEL_W S(150)

static HWND combo_info(Builder *b, int id, const char *title, const char *n, const char *const *items,
                       int count, int sel, const char *info)
{
    HWND c;
    child(b, L"STATIC", title, SS_LEFT | SS_NOPREFIX, -1, 0, b->y + S(4), LABEL_W, S(18), pmd_ui_font());
    c = child(b, L"COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, id, LABEL_W, b->y,
              b->w - LABEL_W, S(240), pmd_ui_font());
    for (int i = 0; i < count; i++)
        SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)pmd_w(items[i]));
    SendMessageW(c, CB_SETCURSEL, (WPARAM)sel, 0);
    b->y += S(28);
    note_info(b, n, LABEL_W, info);
    if (!n || !*n)
        b->y += S(4);
    return c;
}

static HWND combo(Builder *b, int id, const char *title, const char *n, const char *const *items, int count,
                  int sel)
{
    return combo_info(b, id, title, n, items, count, sel, NULL);
}

static HWND combo_names_info(Builder *b, int id, const char *title, const char *n, const char *(*name_at)(int),
                             int sel, const char *info)
{
    const char *items[32];
    int count = 0;
    while (count < 32 && (items[count] = name_at(count)) != NULL)
        count++;
    return combo_info(b, id, title, n, items, count, sel, info);
}

static HWND combo_names(Builder *b, int id, const char *title, const char *n, const char *(*name_at)(int), int sel)
{
    return combo_names_info(b, id, title, n, name_at, sel, NULL);
}

static void level_text(HWND page, int id, int v)
{
    char s[16];
    snprintf(s, sizeof s, "%d %%", v);
    SetDlgItemTextW(page, id + 1, pmd_w(s));
}

/* a level, 0 to 200 %, 100 marked; its value beside it (id + 1) */
static HWND level(Builder *b, int id, const char *title, int value)
{
    HWND t;
    child(b, L"STATIC", title, SS_LEFT | SS_NOPREFIX, -1, 0, b->y + S(4), LABEL_W, S(18), pmd_ui_font());
    t = child(b, TRACKBAR_CLASSW, "", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, id, LABEL_W, b->y,
              b->w - LABEL_W - S(56), S(28), pmd_ui_font());
    SendMessageW(t, TBM_SETRANGE, TRUE, MAKELPARAM(0, PMD85SESSION_LEVEL_MAX));
    SendMessageW(t, TBM_SETTICFREQ, 100, 0);
    SendMessageW(t, TBM_SETLINESIZE, 0, 5);
    SendMessageW(t, TBM_SETPAGESIZE, 0, 25);
    SendMessageW(t, TBM_SETPOS, TRUE, value);
    child(b, L"STATIC", "", SS_LEFT | SS_NOPREFIX, id + 1, b->w - S(50), b->y + S(4), S(50), S(18), pmd_ui_font());
    level_text(b->page, id, value);
    b->y += S(32);
    return t;
}

static int checked(HWND page, int id)
{
    return SendDlgItemMessageW(page, id, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

/* ---- the pages ------------------------------------------------------------------- */

static void refresh_module(void)
{
    HWND page = g_pages[0];
    const char *path = pmd85session_module_file(g_session);
    SendDlgItemMessageW(page, IDC_MODULE, CB_SETCURSEL, (WPARAM)pmd85session_module(g_session), 0);
    SetDlgItemTextW(page, IDC_MODULE_FILE,
                    pmd_w(!*path ? "None chosen: .rmm (32 KB ROM pack) or .mrm (MegaModule)"
                          : pmd85session_module_file_ok(g_session) ? pmd_base(path)
                          : "Missing: choose it again"));
}

static void machine_page(Builder *b)
{
    pmd85session *s = g_session;
    group(b, "Machine", "Changing these restarts the PMD (FujiNet keeps running).");
    combo_names(b, IDC_MODEL, "Model", NULL, pmd85session_model_name, pmd85session_model(s));
    combo_names(b, IDC_MODULE, "ROM module",
                "FujiNet boots FujiNet CONFIG on a PMD 85-2 or 85-2A; other models start it from the monitor",
                pmd85session_module_name, pmd85session_module(s));
    child(b, L"STATIC", "Module file", SS_LEFT | SS_NOPREFIX, -1, 0, b->y + S(5), LABEL_W, S(18), pmd_ui_font());
    child(b, L"STATIC", "", SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, IDC_MODULE_FILE, LABEL_W, b->y + S(5),
          b->w - LABEL_W - S(96), S(18), pmd_ui_font());
    child(b, L"BUTTON", "Choose\xe2\x80\xa6", BS_PUSHBUTTON | WS_TABSTOP, IDC_MODULE_CHOOSE, b->w - S(88), b->y,
          S(88), S(26), pmd_ui_font());
    b->y += S(34);
    check(b, IDC_RAM256, "256 KB RAM expansion", "PMD 85-2A and 85-3", pmd85session_get_int(s, "ram256k", 0));
    check(b, IDC_COMPAT, "PMD 85-2 compatibility",
          "PMD 85-3: starts in the 85-2 mode, which auto-runs the ROM module",
          pmd85session_get_int(s, "compat_mode", 0));
    group(b, "Peripherals", NULL);
    check(b, IDC_PMD32, "PMD 32 disk drive", "On the GPIO port (takes joystick port A)",
          pmd85session_get_int(s, "pmd32", 0));
    check(b, IDC_TFLASH, "Tape flash load",
          "A program's body goes into memory at once; off loads in real time at 1200 Bd",
          pmd85session_get_int(s, "tape_flash", 1));
    check(b, IDC_TSOUND, "Tape sound", "Hear the tape while it plays", pmd85session_get_int(s, "tape_sound", 0));
}

static void video_page(Builder *b)
{
    static const char *const aspects[] = { "TV (4:3)", "Square pixels", "Integer scale" };
    static const char *const scalings[] = { "Sharp", "Nearest", "Smooth" };
    pmd85session *s = g_session;
    group(b, "Picture", NULL);
    combo_names_info(b, IDC_SIGNAL, "Colors", "The computer's output: black-and-white, RGBM or ColorACE (Alt+C)",
                     pmd85session_signal_name, pmd85session_video_signal(s),
                     "What the computer puts out: the stock black-and-white picture (full and half bright, "
                     "blinking), or the RGBM or ColorACE color modification. Alt+C steps through them.");
    combo_names(b, IDC_MONITOR, "Monitor",
                "What it is shown on: a black-and-white or green monitor shows colors as brightness",
                pmd85session_monitor_name, pmd85session_monitor(s));
    combo(b, IDC_ASPECT, "Aspect ratio", NULL, aspects, 3, pmd85session_get_int(s, "aspect_mode", 0));
    combo_info(b, IDC_SCALING, "Scaling", "Sharp: even, crisp pixels at any size", scalings, 3,
               pmd85session_get_int(s, "scaling", 0),
               "Sharp: even, crisp pixels at any size. Nearest: crisp, uneven. Smooth: soft. (Integer scale is "
               "always crisp.)");
}

static void audio_page(Builder *b)
{
    pmd85session *s = g_session;
    const int mif = pmd85session_get_int(s, "mif85", 0) != 0;
    group(b, "Sound", "The levels are balanced: at 100 % the beeper and the MIF 85 sound about as loud.");
    check(b, IDC_SOUND, "Sound", "All of the PMD's sound, and FujiNet's", pmd85session_audio_enabled(s));
    level(b, IDC_BEEPER, "Beeper", pmd85session_beeper_level(s));
    note(b, "The speaker, and the tape", LABEL_W);
    group(b, "MIF 85", NULL);
    check(b, IDC_MIF, "MIF 85 music interface", "SAA1099 sound on ports ECh-EFh (the machine restarts)", mif);
    EnableWindow(level(b, IDC_MIFLEVEL, "MIF 85", pmd85session_mif85_level(s)), mif);
}

/* Drives shows what the chosen pad is set to. */
static void pad_show_plays(void)
{
    HWND page = g_pages[3];
    const int pad = (int)SendDlgItemMessageW(page, IDC_PAD_LIST, CB_GETCURSEL, 0, 0);
    int port = pad >= 0 && pad < pmd85session_gamepad_count(g_session)
             ? pmd85session_gamepad_assignment(g_session, pad) : -1;
    if (port > 1)
        port = -1;
    g_filling = 1;
    SendDlgItemMessageW(page, IDC_PAD_PLAYS, CB_SETCURSEL, (WPARAM)(port + 1), 0);
    g_filling = 0;
}

/* The pad list anew from the session's pads, "Name (joystick 1)" (on open,
 * and whenever the pads or their joysticks changed). */
static void fill_pads(void)
{
    HWND page = g_pages[3], list = GetDlgItem(page, IDC_PAD_LIST);
    const int n = pmd85session_gamepad_count(g_session);
    const int keep = (int)SendMessageW(list, CB_GETCURSEL, 0, 0);
    g_filling = 1;
    g_pad_gen = (int)pmd85session_gamepad_generation(g_session);
    SendMessageW(list, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < n; i++) {
        char nm[96] = "", label[160];
        const int port = pmd85session_gamepad_effective_port(g_session, i);
        pmd85session_gamepad_name(g_session, i, nm, sizeof nm);
        if (port >= 0)
            snprintf(label, sizeof label, "%s (joystick %d)", *nm ? nm : "Gamepad", port + 1);
        else
            snprintf(label, sizeof label, "%s (unused)", *nm ? nm : "Gamepad");
        SendMessageW(list, CB_ADDSTRING, 0, (LPARAM)pmd_w(label));
    }
    if (n == 0)
        SendMessageW(list, CB_ADDSTRING, 0, (LPARAM)L"No gamepads connected");
    SendMessageW(list, CB_SETCURSEL, (WPARAM)(keep >= 0 && keep < n ? keep : 0), 0);
    g_filling = 0;
    EnableWindow(list, n > 0);
    EnableWindow(GetDlgItem(page, IDC_PAD_PLAYS), n > 0);
    pad_show_plays();
}

static void input_page(Builder *b)
{
    static const char *const modes[] = { "Positional", "Natural" };
    static const char *const choices[] = { "Automatic", "Joystick 1", "Joystick 2" };
    static const int ids[] = { IDC_OPEN_CONTROLLERS, IDC_RESET_CONTROLS };
    static const char *const labels[] = { "Open Controllers", "Reset Controls" };
    pmd85session *s = g_session;
    group_info(b, "Keyboard", "F1\xe2\x80\x93" "F12 are K0\xe2\x80\x93K11; Esc and Ctrl are STOP.",
               "F1\xe2\x80\x93" "F12 are K0\xe2\x80\x93K11, Esc and Ctrl are STOP, Tab is C-D, ` is WRK, PgUp/PgDn "
               "are RCL/CLR. The app's keys: Alt+F fullscreen, Alt+C colors, Alt+T tape browser, Alt+P tape "
               "play/stop, Alt+V paste, Alt+F5 RESET, Alt+Shift+F5 cold restart, Alt+F9 Controllers, Alt+F12 "
               "debugger.");
    combo_info(b, IDC_KEYMODE, "Keys", "Positional: keys by their place. Natural: by the character they type.",
               modes, 2, pmd85session_key_mode(s),
               "Positional: each key is the PMD key in its place, on any layout. Natural: a key types the "
               "character it types here (the PMD's Shift as that needs); keys with no character go by place. "
               "Alt+V types the clipboard; any key stops it.");
    check(b, IDC_ZY, "Swap Z and Y", "Positional keys: on for a QWERTY keyboard, off for QWERTZ",
          pmd85session_get_int(s, "exchange_zy", 1));
    check(b, IDC_NUMPAD, "Numeric keypad", "Type digits and operators from the keypad",
          pmd85session_get_int(s, "numpad", 1));
    group_info(b, "Gamepads", "The D-pad steers; A, B, the shoulders and the triggers fire.",
               "Each gamepad drives a 4004/482 joystick: the D-pad steers; A, B, the shoulders and the triggers "
               "fire. Joystick 1 is GPIO port A (not while the PMD 32 is connected), joystick 2 port B. A gamepad "
               "plugged in takes the first free joystick; Drives puts it on one for good.");
    check(b, IDC_JOY, "Joystick 4004/482", "The interface on the GPIO ports (the machine restarts)",
          pmd85session_get_int(s, "joystick", 1));
    combo(b, IDC_PAD_LIST, "Gamepad", NULL, NULL, 0, -1);
    combo(b, IDC_PAD_PLAYS, "Drives", NULL, choices, 3, 0);
    check(b, IDC_ANALOG, "Left stick steers", "The analog stick works as the joystick too, besides the D-pad",
          pmd85session_get_int(s, "analog_stick", 1));
    buttons(b, ids, labels, 2, "Keys and gamepad buttons are mapped in the Controllers window.");
    group_info(b, "Mouse 602", "The pointer over the PMD's screen moves the mouse.",
               "The pointer over the PMD's screen moves the mouse and its buttons are the mouse's (the middle one "
               "presses both). PMD 85-1, -2, -2A, -3 and Consul 2717.");
    check(b, IDC_MOUSE, "Mouse 602", "On port 8Ch (the machine restarts)", pmd85session_get_int(s, "mouse602", 0));
    check(b, IDC_HIDEPTR, "Hide the pointer over the screen", "PMD software draws its own",
          pmd85session_get_int(s, "mouse_hide_pointer", 1));
}

/* The Web UI's line says where it is, or why there is none. */
static void refresh_web(void)
{
    const char *url = pmd85session_fujinet_webui_url(g_session);
    SetDlgItemTextW(g_pages[4], IDC_WEB_STATE,
                    pmd_w(pmd85session_fujinet_external(g_session) ? "The FujiNet is external."
                          : pmd85session_fujinet_running(g_session) && url && *url ? url
                          : "The FujiNet is not running."));
}

static void fujinet_page(Builder *b)
{
    pmd85session *s = g_session;
    char desc[300];
    HWND e;
    snprintf(desc, sizeof desc, "The PMD talks DriveWire to FujiNet through a Becker port, now %s. These apply "
             "when this window closes.", pmd85session_becker_endpoint(s));
    group(b, "FujiNet", desc);
    check(b, IDC_FN_ENABLE, "Built-in FujiNet", NULL, pmd85session_get_int(s, "enable_fujinet", 1));
    check(b, IDC_FN_EXT, "Use external FujiNet", "A FujiNet running elsewhere, e.g. fujinet-pc on another machine",
          pmd85session_get_int(s, "fujinet_external", 0));
    child(b, L"STATIC", "Address:port", SS_LEFT | SS_NOPREFIX, -1, 0, b->y + S(4), LABEL_W, S(18), pmd_ui_font());
    e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", pmd_w(pmd85session_get_str(s, "fujinet_external_addr", "")),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, LABEL_W, b->y, b->w - LABEL_W, S(24),
                        b->page, (HMENU)(INT_PTR)IDC_FN_ADDR, GetModuleHandleW(NULL), NULL);
    SendMessageW(e, WM_SETFONT, (WPARAM)pmd_ui_font(), FALSE);
    SendMessageW(e, EM_SETCUEBANNER, FALSE, (LPARAM)L"host:port");
    EnableWindow(e, pmd85session_get_int(s, "fujinet_external", 0));
    b->y += S(30);
    child(b, L"STATIC", "", SS_LEFT | SS_NOPREFIX, IDC_FN_ADDR_NOTE, LABEL_W, b->y, b->w - LABEL_W, S(18),
          pmd_ui_font());
    b->y += S(22);

    /* what the FujiNet menu has: its Web UI and its SD card's folder */
    b->y += S(8);
    child(b, L"STATIC", "Web UI", SS_LEFT | SS_NOPREFIX, -1, 0, b->y + S(5), LABEL_W, S(18), pmd_ui_font());
    child(b, L"BUTTON", "Open", BS_PUSHBUTTON | WS_TABSTOP, IDC_WEBUI, LABEL_W, b->y, S(88), S(26), pmd_ui_font());
    child(b, L"STATIC", "", SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, IDC_WEB_STATE, LABEL_W + S(96), b->y + S(5),
          b->w - LABEL_W - S(96), S(18), pmd_ui_font());
    b->y += S(34);
    {
        const char *sd = pmd85session_sd_path(s);
        if (sd && *sd) {
            child(b, L"STATIC", "SD folder", SS_LEFT | SS_NOPREFIX, -1, 0, b->y + S(5), LABEL_W, S(18),
                  pmd_ui_font());
            child(b, L"BUTTON", "Open SD Folder", BS_PUSHBUTTON | WS_TABSTOP, IDC_SDFOLDER, LABEL_W, b->y, S(150),
                  S(26), pmd_ui_font());
            b->y += S(32);
            note(b, sd, LABEL_W);
        }
    }
}

/* ---- what the controls do ----------------------------------------------------------- */

static void changed(HWND page, int id, int code)
{
    pmd85session *s = g_session;
    const int sel = (int)SendDlgItemMessageW(page, id, CB_GETCURSEL, 0, 0);
    const int on = checked(page, id);

    switch (id) {
    case IDC_PAD_LIST:
        if (code == CBN_SELCHANGE && !g_filling)
            pad_show_plays();
        break;
    case IDC_PAD_PLAYS:
        if (code == CBN_SELCHANGE && !g_filling) {
            const int pad = (int)SendDlgItemMessageW(page, IDC_PAD_LIST, CB_GETCURSEL, 0, 0);
            /* Automatic = -1; the list's "(joystick N)" follows at the next tick */
            if (pad >= 0 && pad < pmd85session_gamepad_count(s))
                pmd85session_gamepad_assign(s, pad, sel - 1);
        }
        break;
    case IDC_OPEN_CONTROLLERS:
        pmd_controllers_show(pmd_app_window(), s);
        break;
    case IDC_RESET_CONTROLS:
        pmd85session_bindings_reset(s);
        pmd_controllers_refresh();
        break;
    case IDC_WEBUI:
        PostMessageW(pmd_app_window(), WM_COMMAND, IDM_FUJINET_WEBUI, 0);
        break;
    case IDC_SDFOLDER:
        PostMessageW(pmd_app_window(), WM_COMMAND, IDM_SD_FOLDER, 0);
        break;
    case IDC_MODEL:
        if (code == CBN_SELCHANGE && sel != pmd85session_model(s)) {
            pmd85session_set_model(s, sel);
            pmd_app_sync_menu();
        }
        break;
    case IDC_MODULE:
        if (code != CBN_SELCHANGE || sel == pmd85session_module(s))
            break;
        if (sel == PMD85SESSION_MODULE_FILE && !pmd85session_module_file_ok(s))
            pmd_app_choose_module_file(g_win);   /* switches, or the combo goes back */
        else
            pmd85session_set_module(s, sel);
        refresh_module();
        pmd_app_sync_menu();
        break;
    case IDC_MODULE_CHOOSE:
        pmd_app_choose_module_file(g_win);
        refresh_module();
        break;
    case IDC_RAM256:  pmd85session_set_peripheral(s, "ram256k", on); break;
    case IDC_COMPAT:  pmd85session_set_peripheral(s, "compat_mode", on); break;
    case IDC_PMD32:   pmd85session_set_peripheral(s, "pmd32", on); break;
    case IDC_TFLASH:
    case IDC_TSOUND:
        pmd85session_set_tape_options(s, checked(page, IDC_TFLASH), checked(page, IDC_TSOUND));
        break;
    case IDC_SIGNAL:
        if (code == CBN_SELCHANGE) {
            pmd85session_set_video_signal(s, sel);
            pmd_app_sync_menu();
        }
        break;
    case IDC_MONITOR:
        if (code == CBN_SELCHANGE) {
            pmd85session_set_monitor(s, sel);
            pmd_app_sync_menu();
        }
        break;
    case IDC_ASPECT:
    case IDC_SCALING:
        if (code == CBN_SELCHANGE) {
            pmd85session_set_int(s, id == IDC_ASPECT ? "aspect_mode" : "scaling", sel);
            pmd_app_apply_display();
        }
        break;
    case IDC_SOUND:
        if (pmd85session_set_audio_enabled(s, on) != 0)
            pmd_app_toast(pmd85session_last_error(s));
        break;
    case IDC_MIF:
        pmd85session_set_peripheral(s, "mif85", on);
        EnableWindow(GetDlgItem(page, IDC_MIFLEVEL), on);
        break;
    case IDC_KEYMODE:
        if (code == CBN_SELCHANGE)
            pmd85session_set_key_mode(s, sel);
        break;
    case IDC_ZY:
    case IDC_NUMPAD:
        /* read when the machine is built: stored, and a cold restart */
        pmd85session_set_int(s, id == IDC_ZY ? "exchange_zy" : "numpad", on);
        pmd85session_hard_reset(s);
        break;
    case IDC_JOY:
    case IDC_MOUSE:
        pmd85session_set_peripheral(s, id == IDC_JOY ? "joystick" : "mouse602", on);
        fill_pads();
        break;
    case IDC_ANALOG:  pmd85session_set_int(s, "analog_stick", on); break;
    case IDC_HIDEPTR: pmd85session_set_int(s, "mouse_hide_pointer", on); break;
    case IDC_FN_ENABLE:
        pmd85session_set_int(s, "enable_fujinet", on);
        g_session_dirty = 1;
        break;
    case IDC_FN_EXT:
        pmd85session_set_int(s, "fujinet_external", on);
        EnableWindow(GetDlgItem(page, IDC_FN_ADDR), on);
        g_session_dirty = 1;
        break;
    case IDC_FN_ADDR:
        if (code == EN_CHANGE) {
            wchar_t w[128];
            char host[64];
            int port;
            char *text;
            GetDlgItemTextW(page, IDC_FN_ADDR, w, 128);
            text = pmd_utf8(w);
            if (!text)
                break;
            if (pmd85session_parse_hostport(text, host, sizeof host, &port) != 0) {
                SetDlgItemTextW(page, IDC_FN_ADDR_NOTE, L"Not a host:port");
            } else {
                SetDlgItemTextW(page, IDC_FN_ADDR_NOTE, L"");
                if (strcmp(text, pmd85session_get_str(s, "fujinet_external_addr", "")) != 0) {
                    pmd85session_set_str(s, "fujinet_external_addr", text);
                    if (pmd85session_get_int(s, "fujinet_external", 0))
                        g_session_dirty = 1;
                }
            }
            free(text);
        }
        break;
    }
}

static LRESULT CALLBACK page_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        changed(hwnd, LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_HSCROLL: {
        const int id = GetDlgCtrlID((HWND)lp);
        if (id == IDC_BEEPER || id == IDC_MIFLEVEL) {
            const int beeper = (int)SendDlgItemMessageW(g_pages[2], IDC_BEEPER, TBM_GETPOS, 0, 0);
            const int mif = (int)SendDlgItemMessageW(g_pages[2], IDC_MIFLEVEL, TBM_GETPOS, 0, 0);
            level_text(hwnd, id, id == IDC_BEEPER ? beeper : mif);
            pmd85session_set_audio_levels(g_session, beeper, mif);
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        /* the notes greyed; everything on the page's own background */
        HDC dc = (HDC)wp;
        const int id = GetDlgCtrlID((HWND)lp);
        SetBkMode(dc, TRANSPARENT);
        if (id == IDC_NOTE || id == IDC_WEB_STATE)
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        if (id == IDC_FN_ADDR_NOTE)
            SetTextColor(dc, RGB(0xC0, 0x1C, 0x28));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_TIMER:
        if (pmd85session_gamepad_generation(g_session) != (unsigned)g_pad_gen)
            fill_pads();
        refresh_web();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void show_page(int i)
{
    for (int k = 0; k < NPAGES; k++)
        ShowWindow(g_pages[k], k == i ? SW_SHOW : SW_HIDE);
}

static LRESULT CALLBACK prefs_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NOTIFY:
        if (((NMHDR *)lp)->hwndFrom == g_tabs && ((NMHDR *)lp)->code == TCN_SELCHANGE)
            show_page((int)SendMessageW(g_tabs, TCM_GETCURSEL, 0, 0));
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL || LOWORD(wp) == IDOK) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(g_pages[3], IDT_PADS);
        g_win = NULL;
        pmd85session_settings_flush(g_session);
        if (g_session_dirty) {
            g_session_dirty = 0;
            pmd_app_restart_session();
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int pmd_prefs_pretranslate(MSG *msg)
{
    if (!g_win || (msg->hwnd != g_win && !IsChild(g_win, msg->hwnd)))
        return 0;
    if (msg->message == WM_KEYDOWN && msg->wParam == VK_ESCAPE) {
        DestroyWindow(g_win);
        return 1;
    }
    return IsDialogMessageW(g_win, msg);
}

void pmd_prefs_show(HWND owner, pmd85session *session)
{
    static int registered;
    static const char *const titles[NPAGES] = { "Machine", "Video", "Audio", "Input", "FujiNet" };
    void (*const build[NPAGES])(Builder *) = { machine_page, video_page, audio_page, input_page, fujinet_page };
    HINSTANCE inst = GetModuleHandleW(NULL);
    const int margin = S(12), page_w = S(560);
    int tallest = 0;
    RECT tab_area;

    if (g_win) {
        ShowWindow(g_win, SW_SHOWNORMAL);
        SetForegroundWindow(g_win);
        return;
    }
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = prefs_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
        wc.lpszClassName = L"Pmd85Prefs";
        RegisterClassW(&wc);
        wc.lpfnWndProc = page_proc;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hIcon = NULL;
        wc.lpszClassName = L"Pmd85PrefsPage";
        RegisterClassW(&wc);
        registered = 1;
    }
    g_session = session;
    g_session_dirty = 0;
    g_win = CreateWindowExW(WS_EX_CONTROLPARENT, L"Pmd85Prefs", L"Preferences",
                            WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                            S(640), S(600), owner, NULL, inst, NULL);
    g_tabs = CreateWindowExW(0, WC_TABCONTROLW, NULL, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS, 0, 0,
                             1, 1, g_win, (HMENU)(INT_PTR)IDC_TABS, inst, NULL);
    SendMessageW(g_tabs, WM_SETFONT, (WPARAM)pmd_ui_font(), FALSE);
    /* the (i) icons' tooltips: wrapped, and up long enough to read */
    g_tips = CreateWindowExW(0, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, g_win,
                             NULL, inst, NULL);
    SendMessageW(g_tips, TTM_SETMAXTIPWIDTH, 0, S(360));
    SendMessageW(g_tips, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
    for (int i = 0; i < NPAGES; i++) {
        TCITEMW it;
        memset(&it, 0, sizeof it);
        it.mask = TCIF_TEXT;
        it.pszText = (LPWSTR)pmd_w(titles[i]);
        SendMessageW(g_tabs, TCM_INSERTITEMW, (WPARAM)i, (LPARAM)&it);
    }
    for (int i = 0; i < NPAGES; i++) {
        Builder b;
        g_pages[i] = CreateWindowExW(WS_EX_CONTROLPARENT, L"Pmd85PrefsPage", NULL, WS_CHILD, 0, 0, page_w + 2 * margin,
                                     S(2000), g_win, NULL, inst, NULL);
        b.page = g_pages[i];
        b.y = margin;
        b.w = page_w;
        build[i](&b);
        /* the page's controls sit inside its margin */
        {
            HWND c = GetWindow(g_pages[i], GW_CHILD);
            for (; c; c = GetWindow(c, GW_HWNDNEXT)) {
                RECT r;
                GetWindowRect(c, &r);
                MapWindowPoints(NULL, g_pages[i], (POINT *)&r, 2);
                SetWindowPos(c, NULL, r.left + margin, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            }
        }
        if (b.y + margin > tallest)
            tallest = b.y + margin;
    }
    /* the tabs under the pages: created first, they were on top, and their
     * (themed, greyer) body painted over each page's background wherever
     * no control covered it -- the controls stood out as white strips */
    SetWindowPos(g_tabs, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    refresh_module();
    fill_pads();
    refresh_web();
    SetTimer(g_pages[3], IDT_PADS, 500, NULL);

    /* the tabs round the tallest page, the window round the tabs */
    SetRect(&tab_area, 0, 0, page_w + 2 * margin, tallest);
    SendMessageW(g_tabs, TCM_ADJUSTRECT, TRUE, (LPARAM)&tab_area);
    OffsetRect(&tab_area, margin - tab_area.left, margin - tab_area.top);
    MoveWindow(g_tabs, tab_area.left, tab_area.top, tab_area.right - tab_area.left, tab_area.bottom - tab_area.top,
               FALSE);
    {
        RECT inner = tab_area, win = { 0, 0, tab_area.right + margin, tab_area.bottom + margin };
        SendMessageW(g_tabs, TCM_ADJUSTRECT, FALSE, (LPARAM)&inner);
        for (int i = 0; i < NPAGES; i++)
            MoveWindow(g_pages[i], inner.left, inner.top, inner.right - inner.left, inner.bottom - inner.top, FALSE);
        AdjustWindowRectEx(&win, WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, WS_EX_CONTROLPARENT);
        SetWindowPos(g_win, NULL, 0, 0, win.right - win.left, win.bottom - win.top, SWP_NOMOVE | SWP_NOZORDER);
    }
    {   /* PMD85_PREFS_PAGE=input: open on that page (development) */
        const char *pg = getenv("PMD85_PREFS_PAGE");
        int first = 0;
        for (int i = 0; pg && i < NPAGES; i++)
            if (!_stricmp(pg, titles[i])) first = i;
        SendMessageW(g_tabs, TCM_SETCURSEL, (WPARAM)first, 0);
        show_page(first);
    }
    ShowWindow(g_win, SW_SHOW);
}
