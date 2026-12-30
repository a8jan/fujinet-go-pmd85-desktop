/*
 * FujiNet Go PMD 85 -- the native Win32 frontend's main window: the menu bar
 * over the picture (display.c), a status bar (what runs, the FujiNet link,
 * the tape; the PMD's three LEDs and the PMD 32's light), and the one place
 * every key goes (pmd_app_key). The same surface as the GNOME app
 * (frontends/gnome/window.c).
 *
 * KEYS. Every key goes to the PMD but the Alt hotkeys (upstream GPMD85's,
 * and the family's):
 *
 *   Alt+F fullscreen, Alt+C colors, Alt+T tape browser, Alt+P tape
 *   play/stop, Alt+V paste, Alt+F5 RESET, Alt+Shift+F5 cold restart,
 *   Alt+F9 Controllers, Alt+F12 debugger.
 *
 * The PMD keeps more of the keyboard than a Windows app usually leaves:
 * F1-F12 are its K0-K11 (F10 too, which Windows would take for the menu bar)
 * and Ctrl is its STOP. So the menus have no mnemonics and no Ctrl or F-key
 * accelerators (the Alt keys are named after a tab, as text), the menu bar
 * is not opened by F10 or a lone Alt (SC_KEYMENU is refused, but Alt+Space's
 * system menu), and Alt+F4 still closes. AltGr (Ctrl+Alt) types characters:
 * it is no hotkey.
 *
 * A key goes to the session by position (the scan code through its table,
 * the same on any layout) with the character it types for the Natural key
 * mode; Windows' auto-repeat presses go too (the session knows a held key).
 *
 * The Mouse 602 follows the pointer over the picture; clicks go through the
 * display window to this one.
 *
 * Structure from fujinet-go-coco-desktop's frontends/windows/main.c.
 *
 * Copyright (C) 2026 Thomas Cherryhomes, FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "app.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "controllers/controllers_window.h"
#include "debugger/dbg_window.h"
#include "pmd85debug.h"
#include "devgrab.h"
#include "display.h"
#include "fujilog.h"
#include "prefs.h"
#include "resource.h"
#include "tape.h"

#ifndef PMD85_VERSION_STRING
#define PMD85_VERSION_STRING "0.0.0"
#endif

#define IDT_STATUS 1
#define IDT_TOAST  2
#define WM_APP_FUJINET_DONE (WM_APP + 1)
#define TOAST_MS 4000

static pmd85session *g_session;
static HWND g_hwnd, g_display, g_status, g_toast;
static HMENU g_menu, g_disk_menu;
static int g_fullscreen;
static WINDOWPLACEMENT g_prev_placement;
static char g_toast_text[256];
static int g_last_rom_loads;
static unsigned g_pad_event;
static WPARAM g_hot_vk;           /* an Alt hotkey that went down: its repeats and release */
static int g_leds = -1, g_disk = -1;

pmd85session *pmd_app_session(void) { return g_session; }
HWND pmd_app_window(void) { return g_hwnd; }

/* ---- the toast ------------------------------------------------------------------
 * A message in a small box over the bottom of the picture for a few seconds
 * (GNOME's toast). */

static LRESULT CALLBACK toast_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        HBRUSH bg = CreateSolidBrush(RGB(0x20, 0x22, 0x24));
        HGDIOBJ old = SelectObject(dc, pmd_ui_font());
        GetClientRect(hwnd, &r);
        FillRect(dc, &r, bg);
        DeleteObject(bg);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(0xF2, 0xF2, 0xF2));
        DrawTextW(dc, pmd_w(g_toast_text), -1, &r,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, old);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int status_height(void)
{
    RECT r;
    if (!g_status || !IsWindowVisible(g_status))
        return 0;
    GetWindowRect(g_status, &r);
    return r.bottom - r.top;
}

void pmd_app_toast(const char *text)
{
    RECT client;
    SIZE ext = { 0, 0 };
    HDC dc;
    HGDIOBJ old;
    int w, h;

    if (!g_toast || !text || !*text)
        return;
    snprintf(g_toast_text, sizeof g_toast_text, "%s", text);
    dc = GetDC(g_hwnd);
    old = SelectObject(dc, pmd_ui_font());
    GetTextExtentPoint32W(dc, pmd_w(g_toast_text), (int)wcslen(pmd_w(g_toast_text)), &ext);
    SelectObject(dc, old);
    ReleaseDC(g_hwnd, dc);
    GetClientRect(g_hwnd, &client);
    w = ext.cx + S(32);
    if (w > client.right - S(24))
        w = client.right - S(24);
    h = ext.cy + S(18);
    if (w < S(40))
        return;
    SetWindowPos(g_toast, HWND_TOP, (client.right - w) / 2,
                 client.bottom - status_height() - h - S(24), w, h,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);
    SetWindowRgn(g_toast, CreateRoundRectRgn(0, 0, w + 1, h + 1, S(12), S(12)), TRUE);
    InvalidateRect(g_toast, NULL, TRUE);
    SetTimer(g_hwnd, IDT_TOAST, TOAST_MS, NULL);
}

static void toast_error(void)
{
    pmd_app_toast(pmd85session_last_error(g_session));
}

/* ---- display ------------------------------------------------------------------------ */

static void layout(void)
{
    RECT rc;
    if (!g_display)
        return;
    if (g_status && IsWindowVisible(g_status))
        SendMessageW(g_status, WM_SIZE, 0, 0);
    GetClientRect(g_hwnd, &rc);
    MoveWindow(g_display, 0, 0, rc.right, rc.bottom - status_height(), TRUE);
    if (g_status) {
        int parts[2];
        parts[0] = rc.right - S(96);
        parts[1] = -1;
        SendMessageW(g_status, SB_SETPARTS, 2, (LPARAM)parts);
    }
}

void pmd_app_apply_display(void)
{
    pmd85_display_set_options(pmd85session_get_int(g_session, "aspect_mode", 0),
                              pmd85session_get_int(g_session, "scaling", 0));
}

static void toggle_fullscreen(void)
{
    DWORD style = (DWORD)GetWindowLongPtrW(g_hwnd, GWL_STYLE);
    if (!g_fullscreen) {
        MONITORINFO mi;
        memset(&mi, 0, sizeof mi);
        mi.cbSize = sizeof mi;
        g_prev_placement.length = sizeof g_prev_placement;
        if (GetWindowPlacement(g_hwnd, &g_prev_placement) &&
            GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongPtrW(g_hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetMenu(g_hwnd, NULL);
            ShowWindow(g_status, SW_HIDE);
            SetWindowPos(g_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            g_fullscreen = 1;
        }
    } else {
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetMenu(g_hwnd, g_menu);
        ShowWindow(g_status, SW_SHOW);
        SetWindowPlacement(g_hwnd, &g_prev_placement);
        SetWindowPos(g_hwnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        g_fullscreen = 0;
    }
    layout();
}

/* ---- the Mouse 602 ----------------------------------------------------------------------
 * The pointer over the picture, in the PMD's pixels, and its buttons to the
 * session; off the picture is "left the screen". The pointer is hidden over
 * the picture while the machine has the mouse (setting "mouse_hide_pointer").
 * As the GNOME app's display.c. */

static int g_ptr_tracking, g_ptr_hidden;

static unsigned mouse_bits(WPARAM wp)
{
    unsigned b = 0;
    if (wp & MK_LBUTTON) b |= PMD85SESSION_MOUSE_LEFT;
    if (wp & MK_RBUTTON) b |= PMD85SESSION_MOUSE_RIGHT;
    if (wp & MK_MBUTTON) b |= PMD85SESSION_MOUSE_MIDDLE;
    return b;
}

static void mouse_update(int x, int y, unsigned buttons, int in)
{
    RECT pic;
    int fbw, fbh, inside = 0, px = 0, py = 0;
    const int on = pmd85session_mouse_on(g_session);
    if (on && in && pmd85_display_picture(&pic, &fbw, &fbh) && x >= pic.left && x < pic.right &&
        y >= pic.top && y < pic.bottom) {
        inside = 1;
        px = (x - pic.left) * fbw / (pic.right - pic.left);
        py = (y - pic.top) * fbh / (pic.bottom - pic.top);
    }
    if (on)
        pmd85session_mouse(g_session, px, py, inside ? buttons : 0, inside);
    g_ptr_hidden = inside && pmd85session_get_int(g_session, "mouse_hide_pointer", 1);
}

static void on_mouse(UINT msg, WPARAM wp, LPARAM lp)
{
    const int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    if (msg == WM_MOUSELEAVE) {
        g_ptr_tracking = 0;
        mouse_update(0, 0, 0, 0);
        return;
    }
    if (!g_ptr_tracking) {
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, g_hwnd, 0 };
        TrackMouseEvent(&t);
        g_ptr_tracking = 1;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN)
        SetCapture(g_hwnd);
    else if ((msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP) &&
             !(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)))
        ReleaseCapture();
    mouse_update(x, y, mouse_bits(wp), 1);
}

/* ---- keys ----------------------------------------------------------------------------- */

/* A key with no position in the session's table: its X11 keysym. */
static uint32_t fallback_keysym(WPARAM vk)
{
    switch (vk) {
    case VK_RETURN: return 0xFF0D;
    case VK_ESCAPE: return 0xFF1B;
    case VK_TAB:    return 0xFF09;
    case VK_BACK:   return 0xFF08;
    case VK_DELETE: return 0xFFFF;
    case VK_INSERT: return 0xFF63;
    case VK_HOME:   return 0xFF50;
    case VK_END:    return 0xFF57;
    case VK_PRIOR:  return 0xFF55;
    case VK_NEXT:   return 0xFF56;
    case VK_LEFT:   return 0xFF51;
    case VK_UP:     return 0xFF52;
    case VK_RIGHT:  return 0xFF53;
    case VK_DOWN:   return 0xFF54;
    case VK_SPACE:  return ' ';
    default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F12) return 0xFFBE + (uint32_t)(vk - VK_F1);
    if (vk >= '0' && vk <= '9') return (uint32_t)vk;
    if (vk >= 'A' && vk <= 'Z') return (uint32_t)(vk - 'A' + 'a');
    return 0;
}

/* The character a press types under the current layout and modifiers (0 for
 * none, or a control code). The keyboard state is not changed (flag 4), so a
 * dead key still works. From fujinet-go-spectrum-desktop's key_forward.h. */
static uint32_t key_unicode(WPARAM vk, LPARAM lp)
{
    BYTE state[256];
    WCHAR buf[8];
    const UINT scan = (UINT)((lp >> 16) & 0xff);
    int n;
    if (!GetKeyboardState(state)) return 0;
    if ((state[VK_CONTROL] & 0x80) && !(state[VK_MENU] & 0x80))
        state[VK_CONTROL] = state[VK_LCONTROL] = state[VK_RCONTROL] = 0;
    n = ToUnicode((UINT)vk, scan, state, buf, 8, 0x4);
    if (n == 1 && buf[0] >= 0x20 && buf[0] != 0x7f) return (uint32_t)buf[0];
    if (n >= 2 && buf[0] >= 0xD800 && buf[0] < 0xDC00)
        return 0x10000u + (((uint32_t)buf[0] - 0xD800u) << 10) + ((uint32_t)buf[1] - 0xDC00u);
    return 0;
}

static void paste(void);
static void tape_play_stop(void);

/* An Alt hotkey; 0 when vk is none. */
static int hotkey(WPARAM vk)
{
    switch (vk) {
    case 'F':
        toggle_fullscreen();
        return 1;
    case 'C':
        pmd85session_set_video_signal(g_session, (pmd85session_video_signal(g_session) + 1) %
                                                     PMD85SESSION_SIGNAL_COUNT);
        pmd_app_sync_menu();
        return 1;
    case 'T':
        pmd_tape_window_show(g_hwnd, g_session);
        return 1;
    case 'P':
        tape_play_stop();
        return 1;
    case 'V':
        paste();
        return 1;
    case VK_F5:
        if (GetKeyState(VK_SHIFT) & 0x8000) {
            pmd85session_hard_reset(g_session);
            pmd_app_toast("Cold restart");
        } else {
            pmd_app_reset();
        }
        return 1;
    case VK_F9:   /* the family's F9; plain F9 is the PMD's K8 */
        pmd_controllers_toggle(g_hwnd, g_session);
        return 1;
    case VK_F12:
        pmd85_debugger_toggle(g_hwnd, g_session);
        return 1;
    }
    return 0;
}

int pmd_app_key(UINT msg, WPARAM vk, LPARAM lp)
{
    const int down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    const int repeat = down && (lp & (1 << 30));
    const int alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const unsigned scan = (unsigned)((lp >> 16) & 0xff);
    const int extended = (lp >> 24) & 1;
    uint32_t usage;

    if (g_hot_vk && vk == g_hot_vk) {
        if (!down)
            g_hot_vk = 0;
        return 1;
    }
    /* Alt, not AltGr (which is Ctrl+Alt and types characters) */
    if (down && alt && !ctrl && !repeat && hotkey(vk)) {
        g_hot_vk = vk;
        return 1;
    }
    if (down && alt && !ctrl && (vk == VK_F4 || vk == VK_SPACE))
        return 0;
    usage = pmd85session_hid_from_win_scancode(scan, extended);
    pmd85session_key_event(g_session, down, usage, usage ? 0 : fallback_keysym(vk),
                           down ? key_unicode(vk, lp) : 0);
    return 1;
}

/* ---- the machine ------------------------------------------------------------------------ */

void pmd_app_reset(void)
{
    pmd85session_reset(g_session);
    pmd_app_toast("RESET");
}

static void check_radio(HMENU m, UINT base, int value)
{
    CheckMenuRadioItem(m, base, base + IDM_RADIO_SPAN - 1, base + (UINT)value, MF_BYCOMMAND);
}

void pmd_app_sync_menu(void)
{
    if (!g_menu)
        return;
    check_radio(g_menu, IDM_MODEL_BASE, pmd85session_model(g_session));
    check_radio(g_menu, IDM_MODULE_BASE, pmd85session_module(g_session));
    check_radio(g_menu, IDM_SIGNAL_BASE, pmd85session_video_signal(g_session));
    check_radio(g_menu, IDM_MONITOR_BASE, pmd85session_monitor(g_session));
}

static void show_start_warnings(void)
{
    const char *w = pmd85session_fujinet_warning(g_session);
    if (!pmd85session_is_running(g_session))
        toast_error();
    else if (w && *w)
        pmd_app_toast(w);
}

void pmd_app_restart_session(void)
{
    pmd85session_start_opts opts;
    pmd85session_stop(g_session);
    pmd85session_default_opts(g_session, &opts);
    pmd85session_start(g_session, &opts);
    show_start_warnings();
    pmd_app_sync_menu();
    pmd_controllers_refresh();
}

int pmd_app_choose_module_file(HWND owner)
{
    char *path = pmd_open_file(owner ? owner : g_hwnd, L"Choose ROM Module File",
                               L"ROM modules (*.rmm, *.mrm)\0*.rmm;*.mrm\0All files\0*.*\0",
                               pmd85session_module_file(g_session));
    int chosen = 0;
    if (path) {
        if (pmd85session_set_module_file(g_session, path) == 0) {
            char msg[300];
            snprintf(msg, sizeof msg, "ROM module: %s", pmd_base(path));
            pmd_app_toast(msg);
            chosen = 1;
        } else {
            toast_error();
        }
        free(path);
    }
    pmd_app_sync_menu();
    return chosen;
}

static void set_model(int model)
{
    const int mod = pmd85session_module(g_session);
    const char *name = pmd85session_model_name(model);
    const char *hint;
    char msg[300];
    pmd85session_set_model(g_session, model);
    pmd_app_sync_menu();
    hint = pmd85session_module_hint(g_session, model, mod);
    if (!pmd85session_module_supported(model, mod))
        snprintf(msg, sizeof msg, "%s (no %s module on this model)", name,
                 pmd85session_module_name(mod));
    else if (hint)
        snprintf(msg, sizeof msg, "%s. %s", name, hint);
    else
        snprintf(msg, sizeof msg, "%s", name);
    pmd_app_toast(msg);
    pmd_controllers_refresh();
}

/* Paste: the clipboard's text typed into the PMD. */
static void paste(void)
{
    char *text = NULL;
    if (OpenClipboard(g_hwnd)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *w = h ? GlobalLock(h) : NULL;
        if (w) {
            text = pmd_utf8(w);
            GlobalUnlock(h);
        }
        CloseClipboard();
    }
    if (!text || !*text)
        pmd_app_toast("No text to paste");
    else if (pmd85session_paste(g_session, text) == 0)
        pmd_app_toast("Nothing the PMD can type");
    else
        pmd_app_toast("Typing the clipboard \xe2\x80\x94 any key stops it");
    free(text);
}

/* ---- the tape deck -------------------------------------------------------------------- */

static const wchar_t TAPE_FILTER[] = L"PMD 85 tapes (*.ptp, *.pmd)\0*.ptp;*.pmd\0All files\0*.*\0";

static void tape_result(int rc, const char *done)
{
    if (rc != 0)
        toast_error();
    else if (done)
        pmd_app_toast(done);
}

static void tape_play_stop(void)
{
    pmd85session_tape_info t;
    pmd85session_tape_get_info(g_session, &t);
    tape_result(t.playing ? pmd85session_tape_stop(g_session) : pmd85session_tape_play(g_session), NULL);
}

void pmd_app_tape_open(HWND owner, int append)
{
    pmd85session_tape_info t;
    char msg[400];
    char *path;
    int before, rc;

    pmd85session_tape_get_info(g_session, &t);
    path = pmd_open_file(owner ? owner : g_hwnd, append ? L"Append Tape" : L"Load Tape", TAPE_FILTER,
                         t.path);
    if (!path)
        return;
    before = t.blocks;
    rc = append ? pmd85session_tape_append(g_session, path) : pmd85session_tape_load(g_session, path);
    if (rc < 0) {
        toast_error();
        free(path);
        return;
    }
    pmd85session_tape_get_info(g_session, &t);
    if (rc > 0)
        snprintf(msg, sizeof msg, "%s: %s", pmd_base(path), pmd85session_last_error(g_session));
    else if (append && before > 0)
        snprintf(msg, sizeof msg, "%s: %d file%s added to the tape", pmd_base(path), t.blocks - before,
                 t.blocks - before == 1 ? "" : "s");
    else
        snprintf(msg, sizeof msg, "Tape: %s, %d file%s. Load it on the PMD (e.g. MGLD nn), then Play",
                 pmd_base(path), t.blocks, t.blocks == 1 ? "" : "s");
    pmd_app_toast(msg);
    free(path);
}

void pmd_app_tape_save(HWND owner)
{
    pmd85session_tape_info t;
    char *path;
    pmd85session_tape_get_info(g_session, &t);
    path = pmd_save_file(owner ? owner : g_hwnd, L"Save Tape As", TAPE_FILTER,
                         t.path[0] ? t.path : "tape.ptp", L"ptp");
    if (!path)
        return;
    if (pmd85session_tape_save(g_session, path) != 0) {
        toast_error();
    } else {
        char msg[300];
        snprintf(msg, sizeof msg, "Tape saved as %s", pmd_base(path));
        pmd_app_toast(msg);
    }
    free(path);
}

void pmd_app_tape_eject(HWND owner)
{
    pmd85session_tape_info t;
    pmd85session_tape_get_info(g_session, &t);
    if (t.recorded) {
        /* what the PMD saved to tape is only in the deck so far */
        static const TASKDIALOG_BUTTON buttons[] = {
            { 100, L"Save As\u2026" },
            { 101, L"Eject" },
        };
        TASKDIALOGCONFIG tc;
        int pressed = IDCANCEL;
        memset(&tc, 0, sizeof tc);
        tc.cbSize = sizeof tc;
        tc.hwndParent = owner ? owner : g_hwnd;
        tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        tc.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        tc.pszWindowTitle = L"Tape";
        tc.pszMainInstruction = L"Eject the tape?";
        tc.pszContent = L"The tape has recordings or changes that are not saved to a file.";
        tc.pButtons = buttons;
        tc.cButtons = 2;
        tc.nDefaultButton = IDCANCEL;
        if (FAILED(TaskDialogIndirect(&tc, &pressed, NULL, NULL)))
            pressed = MessageBoxW(tc.hwndParent, L"The tape has unsaved recordings. Eject it anyway?",
                                  L"Tape", MB_YESNO | MB_ICONWARNING) == IDYES ? 101 : IDCANCEL;
        if (pressed == 100)
            pmd_app_tape_save(owner);
        else if (pressed == 101)
            tape_result(pmd85session_tape_eject(g_session), "Tape ejected");
        return;
    }
    tape_result(pmd85session_tape_eject(g_session), "Tape ejected");
}

int pmd_app_tape_file(int delta)
{
    pmd85session_tape_info t;
    pmd85session_tape_block *b;
    int n, to = -1;
    pmd85session_tape_get_info(g_session, &t);
    if (t.blocks == 0)
        return -1;
    b = calloc((size_t)t.blocks, sizeof *b);
    if (!b)
        return -1;
    n = pmd85session_tape_blocks(g_session, b, t.blocks, NULL);
    if (n > t.blocks) n = t.blocks;
    for (int i = t.current + delta; i >= 0 && i < n; i += delta)
        if (b[i].number >= 0) {
            to = i;
            break;
        }
    free(b);
    return to;
}

int pmd_app_tape_step(int delta)
{
    pmd85session_tape_info t;
    const int to = pmd_app_tape_file(delta);
    if (to < 0)
        return -1;
    pmd85session_tape_get_info(g_session, &t);
    if (t.playing)
        pmd85session_tape_stop(g_session);
    return pmd85session_tape_seek(g_session, to);
}

static void tape_step_toast(int delta)
{
    pmd85session_tape_info t;
    char msg[160];
    if (pmd_app_tape_step(delta) != 0)
        return;
    pmd85session_tape_get_info(g_session, &t);
    snprintf(msg, sizeof msg, "Tape at %s (%d of %d)", t.block, t.current + 1, t.blocks);
    pmd_app_toast(msg);
}

/* ---- the PMD 32's disks ----------------------------------------------------------------- */

static void rebuild_disk_menu(void)
{
    pmd85session_disk_info info;
    pmd85session_disk_get_info(g_session, &info);
    while (GetMenuItemCount(g_disk_menu) > 0)
        DeleteMenu(g_disk_menu, 0, MF_BYPOSITION);
    AppendMenuW(g_disk_menu, MF_STRING, IDM_PMD32,
                info.enabled ? L"Disconnect the PMD 32" : L"Connect the PMD 32");
    AppendMenuW(g_disk_menu, MF_SEPARATOR, 0, NULL);
    for (int d = 0; d < 4; d++) {
        HMENU sub = CreatePopupMenu();
        char label[300];
        snprintf(label, sizeof label, "%c: %s", 'A' + d, info.path[d][0] ? pmd_base(info.path[d]) : "empty");
        AppendMenuW(sub, MF_STRING, IDM_DISK_INSERT + (UINT)d, L"Insert Disk\u2026");
        if (info.path[d][0])
            AppendMenuW(sub, MF_STRING, IDM_DISK_EJECT + (UINT)d, L"Eject");
        AppendMenuW(sub, MF_STRING | (info.wp[d] ? MF_CHECKED : 0), IDM_DISK_WP + (UINT)d,
                    L"Write Protected");
        AppendMenuW(g_disk_menu, MF_POPUP, (UINT_PTR)sub, pmd_w(label));
    }
}

static void disk_insert(int d)
{
    pmd85session_disk_info info;
    const char *from = NULL;   /* this drive's disk, or another one's */
    char title[64], msg[400];
    char *path;
    pmd85session_disk_get_info(g_session, &info);
    for (int k = 0; !from && k < 4; k++)
        if (info.path[(d + k) % 4][0]) from = info.path[(d + k) % 4];
    snprintf(title, sizeof title, "Insert a Disk into Drive %c", 'A' + d);
    path = pmd_open_file(g_hwnd, pmd_w(title), L"PMD 32 disks (*.p32)\0*.p32\0All files\0*.*\0", from);
    if (!path)
        return;
    if (pmd85session_disk_insert(g_session, d, path, info.wp[d]) != 0) {
        toast_error();
    } else {
        snprintf(msg, sizeof msg,
                 info.enabled ? "Drive %c: %s"
                              : "Drive %c: %s -- the PMD 32 is not connected (PMD 32 Disks > Connect the PMD 32)",
                 'A' + d, pmd_base(path));
        pmd_app_toast(msg);
    }
    free(path);
}

/* ---- FujiNet ------------------------------------------------------------------------------ */

static void import_sd(void)
{
    OPENFILENAMEW ofn;
    static wchar_t files[32768];
    char dest[1024], last[300] = "", msg[400];
    int ok = 0, failed = 0;
    wchar_t *p;

    memset(&ofn, 0, sizeof ofn);
    files[0] = 0;
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"ROM modules (*.rmm, *.mrm)\0*.rmm;*.mrm\0All files\0*.*\0";
    ofn.lpstrFile = files;
    ofn.nMaxFile = sizeof files / sizeof files[0];
    ofn.lpstrTitle = L"Import to FujiNet's SD Card";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn))
        return;
    /* one file: its path; several: the folder, then each name */
    p = files + wcslen(files) + 1;
    if (!*p) {
        p = files;
        files[wcslen(files) + 1] = 0;
    }
    for (; *p; p += wcslen(p) + 1) {
        wchar_t full[4096];
        char *u;
        if (p == files)
            lstrcpynW(full, files, 4096);
        else
            _snwprintf(full, 4096, L"%ls\\%ls", files, p);
        full[4095] = 0;
        u = pmd_utf8(full);
        if (u && pmd85session_import_media(g_session, u, dest, sizeof dest) == 0) {
            snprintf(last, sizeof last, "%s", pmd_base(dest));
            ok++;
        } else {
            failed++;
        }
        free(u);
        if (p == files)
            break;
    }
    if (failed && !ok)
        snprintf(msg, sizeof msg, "%s", pmd85session_last_error(g_session));
    else if (failed)
        snprintf(msg, sizeof msg, "%d copied to FujiNet's SD card, %d could not be", ok, failed);
    else if (ok == 1)
        snprintf(msg, sizeof msg, "Copied %s to FujiNet's SD card: mount it from CONFIG", last);
    else
        snprintf(msg, sizeof msg, "%d copied to FujiNet's SD card: mount them from CONFIG", ok);
    pmd_app_toast(msg);
}

/* The restart waits for FujiNet's listener (a second or so): off the UI
 * thread, back here with WM_APP_FUJINET_DONE. */
static DWORD WINAPI fujinet_restart_thread(LPVOID arg)
{
    (void)arg;
    PostMessageW(g_hwnd, WM_APP_FUJINET_DONE, (WPARAM)pmd85session_fujinet_restart(g_session), 0);
    return 0;
}

static void fujinet_restart(void)
{
    HANDLE t;
    if (pmd85session_fujinet_external(g_session)) {
        pmd_app_toast("FujiNet is external: restart it where it runs");
        return;
    }
    if (!pmd85session_get_int(g_session, "enable_fujinet", 1)) {
        pmd_app_toast("The built-in FujiNet is off (Preferences)");
        return;
    }
    EnableMenuItem(g_menu, IDM_FUJINET_RESTART, MF_GRAYED);
    pmd_app_toast("Restarting FujiNet\xe2\x80\xa6");
    t = CreateThread(NULL, 0, fujinet_restart_thread, NULL, 0, NULL);
    if (t)
        CloseHandle(t);
}

/* ---- status: what runs, the FujiNet link, the tape, the LEDs --------------------------------- */

static void status_tick(void)
{
    pmd85session *s = g_session;
    const int leds = pmd85session_leds(s), page = pmd85session_mega_page(s);
    int last = 0;
    const int loads = pmd85session_rom_loads(s, &last);
    const int sig = pmd85session_video_signal(s), mon = pmd85session_monitor(s);
    const int plain = sig == PMD85SESSION_SIGNAL_BW ? mon != PMD85SESSION_MONITOR_GREEN
                                                    : mon == PMD85SESSION_MONITOR_COLOR;
    pmd85session_tape_info t;
    pmd85session_disk_info di;
    char text[512];
    size_t n;
    const char *link;
    int disk;

    if (!pmd85session_is_running(s))
        link = "stopped";
    else if (pmd85session_fujinet_link(s))
        link = pmd85session_fujinet_external(s) ? "external FujiNet" : "FujiNet linked";
    else if (pmd85session_fujinet_running(s) || pmd85session_fujinet_external(s))
        link = "FujiNet not linked";
    else
        link = "no FujiNet";

    n = (size_t)snprintf(text, sizeof text, "%s \xc2\xb7 %s", pmd85session_model_name(pmd85session_model(s)),
                         pmd85session_signal_name(sig));
    if (!plain && n < sizeof text)
        n += (size_t)snprintf(text + n, sizeof text - n, " on %s", pmd85session_monitor_name(mon));
    if (n < sizeof text)
        n += (size_t)snprintf(text + n, sizeof text - n, " \xc2\xb7 %s", link);
    if (page >= 0 && pmd85session_mega_size(s) > 32 * 1024 && n < sizeof text)
        n += (size_t)snprintf(text + n, sizeof text - n, " \xc2\xb7 MRM #%d", page);
    pmd85session_tape_get_info(s, &t);
    if (t.blocks > 0 && n < sizeof text) {
        const char *blk = strcmp(t.block, "..") ? t.block : "data";
        if (t.playing && t.progress_max > 0)
            snprintf(text + n, sizeof text - n, " \xc2\xb7 Tape \xe2\x96\xb6 %s %d%%", blk,
                     t.progress * 100 / t.progress_max);
        else
            snprintf(text + n, sizeof text - n, " \xc2\xb7 Tape %s (%d/%d)%s", blk, t.current + 1, t.blocks,
                     t.recorded ? ", recorded" : "");
    }
    {
        wchar_t cur[600];
        SendMessageW(g_status, SB_GETTEXTW, 0, (LPARAM)cur);
        if (wcscmp(cur, pmd_w(text)) != 0)
            SendMessageW(g_status, SB_SETTEXTW, 0, (LPARAM)pmd_w(text));
    }

    EnableMenuItem(g_menu, IDM_TAPE_PLAY, t.blocks > 0 && !t.playing ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_menu, IDM_TAPE_STOP, t.playing ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_menu, IDM_TAPE_REWIND, t.blocks > 0 ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_menu, IDM_TAPE_PREV, pmd_app_tape_file(-1) >= 0 ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_menu, IDM_TAPE_NEXT, pmd_app_tape_file(1) >= 0 ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_menu, IDM_TAPE_EJECT, t.blocks > 0 ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_menu, IDM_TAPE_SAVE, t.blocks > 0 ? MF_ENABLED : MF_GRAYED);

    /* the LEDs and the PMD 32's light: the status bar's owner-drawn part */
    pmd85session_disk_get_info(s, &di);
    disk = di.present ? (di.activity ? 2 : 1) : 0;
    if (leds != g_leds || disk != g_disk) {
        g_leds = leds;
        g_disk = disk;
        SendMessageW(g_status, SB_SETTEXTW, 1 | SBT_OWNERDRAW, 0);
    }

    {   /* a gamepad plugged in or out */
        char msg[160];
        const unsigned serial = pmd85session_gamepad_last_event(s, msg, sizeof msg);
        if (serial != g_pad_event) {
            g_pad_event = serial;
            if (msg[0])
                pmd_app_toast(msg);
            pmd_controllers_refresh();
        }
    }
    if (loads != g_last_rom_loads) {
        char msg[96];
        g_last_rom_loads = loads;
        snprintf(msg, sizeof msg, "ROM module loaded from FujiNet (%d KB)", (last + 1023) / 1024);
        pmd_app_toast(msg);
    }
}

/* The PMD 85's three keyboard LEDs, as in GPMD85Emulator's status bar
 * (yellow, red, blue), and before them the PMD 32's light when it is there. */
static void draw_leds(const DRAWITEMSTRUCT *di)
{
    static const COLORREF on[3] = { RGB(0xe8, 0xc8, 0x32), RGB(0xe0, 0x40, 0x40), RGB(0x40, 0x80, 0xf0) };
    const int d = S(10), gap = S(5);
    RECT r = di->rcItem;
    int x = r.right - S(8) - 3 * d - 2 * gap;
    const int y = (r.top + r.bottom - d) / 2;
    HGDIOBJ oldpen = SelectObject(di->hDC, GetStockObject(NULL_PEN));
    COLORREF bg = GetSysColor(COLOR_BTNFACE);

    if (g_disk > 0) {   /* a small floppy: dark when idle, the accent when busy */
        HBRUSH b = CreateSolidBrush(g_disk == 2 ? RGB(0x55, 0x79, 0x92) : RGB(0x90, 0x90, 0x90));
        HGDIOBJ old = SelectObject(di->hDC, b);
        Rectangle(di->hDC, x - S(20), y - S(1), x - S(20) + d + S(2), y + d + S(1));
        SelectObject(di->hDC, old);
        DeleteObject(b);
    }
    for (int i = 0; i < 3; i++, x += d + gap) {
        /* off: the colour at 18 % over the bar */
        const COLORREF c = on[i];
        const COLORREF off = RGB((GetRValue(c) * 18 + GetRValue(bg) * 82) / 100,
                                 (GetGValue(c) * 18 + GetGValue(bg) * 82) / 100,
                                 (GetBValue(c) * 18 + GetBValue(bg) * 82) / 100);
        HBRUSH b = CreateSolidBrush((g_leds >= 0 && (g_leds & (1 << i))) ? c : off);
        HGDIOBJ old = SelectObject(di->hDC, b);
        Ellipse(di->hDC, x, y, x + d + 1, y + d + 1);
        SelectObject(di->hDC, old);
        DeleteObject(b);
    }
    SelectObject(di->hDC, oldpen);
}

/* ---- the menu --------------------------------------------------------------------------------- */

static HMENU radio_menu(const char *(*name_at)(int), UINT base, int current)
{
    HMENU m = CreatePopupMenu();
    const char *label;
    for (int i = 0; (label = name_at(i)) != NULL && i < IDM_RADIO_SPAN; i++) {
        /* the names come from the core: a "&" in one ("Black & White") is text,
         * not the menu's mnemonic mark */
        char text[128];
        size_t n = 0;
        for (const char *c = label; *c && n + 2 < sizeof text; c++) {
            if (*c == '&')
                text[n++] = '&';
            text[n++] = *c;
        }
        text[n] = 0;
        AppendMenuW(m, MF_STRING, base + (UINT)i, pmd_w(text));
    }
    CheckMenuRadioItem(m, base, base + IDM_RADIO_SPAN - 1, base + (UINT)current, MF_BYCOMMAND);
    return m;
}

static HMENU build_menu(void)
{
    HMENU bar = CreateMenu(), machine = CreatePopupMenu(), tape = CreatePopupMenu();
    HMENU view = CreatePopupMenu(), fujinet = CreatePopupMenu();
    HMENU settings = CreatePopupMenu(), help = CreatePopupMenu();
    HMENU module = radio_menu(pmd85session_module_name, IDM_MODULE_BASE, pmd85session_module(g_session));

    AppendMenuW(machine, MF_POPUP, (UINT_PTR)radio_menu(pmd85session_model_name, IDM_MODEL_BASE,
                                                        pmd85session_model(g_session)), L"Model");
    AppendMenuW(module, MF_SEPARATOR, 0, NULL);
    AppendMenuW(module, MF_STRING, IDM_MODULE_FILE, L"Choose Module File\u2026");
    AppendMenuW(machine, MF_POPUP, (UINT_PTR)module, L"ROM Module");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_BROWSER, L"Tape Browser\tAlt+T");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_LOAD, L"Load Tape\u2026");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_SAVE, L"Save Tape As\u2026");
    AppendMenuW(tape, MF_SEPARATOR, 0, NULL);
    AppendMenuW(tape, MF_STRING, IDM_TAPE_PLAY, L"Play\tAlt+P");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_STOP, L"Stop\tAlt+P");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_PREV, L"Previous File");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_NEXT, L"Next File");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_REWIND, L"Rewind");
    AppendMenuW(tape, MF_STRING, IDM_TAPE_EJECT, L"Eject");
    AppendMenuW(machine, MF_POPUP, (UINT_PTR)tape, L"Tape");
    g_disk_menu = CreatePopupMenu();
    AppendMenuW(machine, MF_POPUP, (UINT_PTR)g_disk_menu, L"PMD 32 Disks");
    AppendMenuW(machine, MF_SEPARATOR, 0, NULL);
    AppendMenuW(machine, MF_STRING, IDM_PASTE, L"Paste Text\tAlt+V");
    AppendMenuW(machine, MF_STRING, IDM_CONTROLLERS, L"Controllers\tAlt+F9");
    AppendMenuW(machine, MF_STRING, IDM_RESET, L"RESET\tAlt+F5");
    AppendMenuW(machine, MF_STRING, IDM_COLD, L"Cold Restart\tAlt+Shift+F5");
    AppendMenuW(machine, MF_SEPARATOR, 0, NULL);
    AppendMenuW(machine, MF_STRING, IDM_EXIT, L"Exit\tAlt+F4");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)machine, L"Machine");

    {   /* the computer's colours and the monitor: a submenu each, as in the KDE app */
        HMENU sig = radio_menu(pmd85session_signal_name, IDM_SIGNAL_BASE, pmd85session_video_signal(g_session));
        HMENU mon = radio_menu(pmd85session_monitor_name, IDM_MONITOR_BASE, pmd85session_monitor(g_session));
        AppendMenuW(view, MF_POPUP, (UINT_PTR)sig, L"Colors\tAlt+C");
        AppendMenuW(view, MF_POPUP, (UINT_PTR)mon, L"Monitor");
    }
    AppendMenuW(view, MF_STRING, IDM_FULLSCREEN, L"Fullscreen\tAlt+F");
    AppendMenuW(view, MF_STRING, IDM_DEBUGGER, L"Debugger\tAlt+F12");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"View");

    AppendMenuW(fujinet, MF_STRING, IDM_FUJINET_WEBUI, L"FujiNet Web UI");
    AppendMenuW(fujinet, MF_STRING, IDM_FUJINET_LOG, L"Console Log");
    AppendMenuW(fujinet, MF_STRING, IDM_FUJINET_RESTART, L"Restart FujiNet");
    AppendMenuW(fujinet, MF_STRING, IDM_IMPORT_SD, L"Import to SD Card\u2026");
    AppendMenuW(fujinet, MF_STRING, IDM_SD_FOLDER, L"Open SD Folder");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)fujinet, L"FujiNet");

    AppendMenuW(settings, MF_STRING, IDM_PREFERENCES, L"Preferences\u2026");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)settings, L"Settings");

    AppendMenuW(help, MF_STRING, IDM_ABOUT, L"About FujiNet Go PMD 85");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, L"Help");
    return bar;
}

static void about(void)
{
    MSGBOXPARAMSW mb;
    char text[600];
    snprintf(text, sizeof text,
             PMD85_APP_NAME " " PMD85_VERSION_STRING "\n"
             "Self-contained Tesla PMD 85 with built-in FujiNet.\n"
             "Emulation by GPMD85Emulator (Roman and Martin Bor\xc3\xadk).\n\n"
             "FujiNet Go contributors \xc2\xb7 GPL-3.0-or-later\n"
             "https://fujinet.online/\n\n"
             "Display: %s",
             pmd85_display_renderer());
    memset(&mb, 0, sizeof mb);
    mb.cbSize = sizeof mb;
    mb.hwndOwner = g_hwnd;
    mb.hInstance = GetModuleHandleW(NULL);
    mb.lpszText = pmd_w(text);
    mb.lpszCaption = L"About FujiNet Go PMD 85";
    mb.dwStyle = MB_OK | MB_USERICON;
    mb.lpszIcon = MAKEINTRESOURCEW(IDI_APPICON);
    MessageBoxIndirectW(&mb);
}

static void command(UINT id)
{
    if (id >= IDM_MODEL_BASE && id < IDM_MODEL_BASE + IDM_RADIO_SPAN) {
        set_model((int)(id - IDM_MODEL_BASE));
    } else if (id >= IDM_MODULE_BASE && id < IDM_MODULE_BASE + IDM_RADIO_SPAN) {
        const int m = (int)(id - IDM_MODULE_BASE);
        /* "Module file" with nothing (left) to load asks for one first */
        if (m == PMD85SESSION_MODULE_FILE && !pmd85session_module_file_ok(g_session))
            pmd_app_choose_module_file(g_hwnd);
        else
            pmd85session_set_module(g_session, m);
        pmd_app_sync_menu();
    } else if (id >= IDM_SIGNAL_BASE && id < IDM_SIGNAL_BASE + IDM_RADIO_SPAN) {
        pmd85session_set_video_signal(g_session, (int)(id - IDM_SIGNAL_BASE));
        pmd_app_sync_menu();
    } else if (id >= IDM_MONITOR_BASE && id < IDM_MONITOR_BASE + IDM_RADIO_SPAN) {
        pmd85session_set_monitor(g_session, (int)(id - IDM_MONITOR_BASE));
        pmd_app_sync_menu();
    } else if (id >= IDM_DISK_INSERT && id < IDM_DISK_INSERT + 4) {
        disk_insert((int)(id - IDM_DISK_INSERT));
    } else if (id >= IDM_DISK_EJECT && id < IDM_DISK_EJECT + 4) {
        char msg[64];
        if (pmd85session_disk_eject(g_session, (int)(id - IDM_DISK_EJECT)) != 0) {
            toast_error();
        } else {
            snprintf(msg, sizeof msg, "Drive %c ejected", 'A' + (int)(id - IDM_DISK_EJECT));
            pmd_app_toast(msg);
        }
    } else if (id >= IDM_DISK_WP && id < IDM_DISK_WP + 4) {
        pmd85session_disk_info info;
        const int d = (int)(id - IDM_DISK_WP);
        pmd85session_disk_get_info(g_session, &info);
        if (pmd85session_disk_protect(g_session, d, !info.wp[d]) != 0)
            toast_error();
    } else switch (id) {
    case IDM_PMD32: {
        pmd85session_disk_info info;
        pmd85session_disk_get_info(g_session, &info);
        pmd85session_set_peripheral(g_session, "pmd32", !info.enabled);
        pmd_app_toast(!info.enabled ? "PMD 32 connected: the machine restarted with the disks in"
                                    : "PMD 32 disconnected: the machine restarted without it");
        break;
    }
    case IDM_MODULE_FILE:     pmd_app_choose_module_file(g_hwnd); break;
    case IDM_TAPE_BROWSER:    pmd_tape_window_show(g_hwnd, g_session); break;
    case IDM_TAPE_LOAD:       pmd_app_tape_open(g_hwnd, 0); break;
    case IDM_TAPE_SAVE:       pmd_app_tape_save(g_hwnd); break;
    case IDM_TAPE_PLAY:       tape_result(pmd85session_tape_play(g_session), NULL); break;
    case IDM_TAPE_STOP:       tape_result(pmd85session_tape_stop(g_session), NULL); break;
    case IDM_TAPE_PREV:       tape_step_toast(-1); break;
    case IDM_TAPE_NEXT:       tape_step_toast(1); break;
    case IDM_TAPE_REWIND:     tape_result(pmd85session_tape_rewind(g_session), "Tape rewound"); break;
    case IDM_TAPE_EJECT:      pmd_app_tape_eject(g_hwnd); break;
    case IDM_PASTE:           paste(); break;
    case IDM_CONTROLLERS:     pmd_controllers_toggle(g_hwnd, g_session); break;
    case IDM_RESET:           pmd_app_reset(); break;
    case IDM_COLD:
        pmd85session_hard_reset(g_session);
        pmd_app_toast("Cold restart");
        break;
    case IDM_FULLSCREEN:      toggle_fullscreen(); break;
    case IDM_DEBUGGER:        pmd85_debugger_show(g_hwnd, g_session); break;
    case IDM_FUJINET_WEBUI:
        if (pmd85session_fujinet_external(g_session))
            pmd_app_toast("FujiNet is external: use its own web UI");
        else if (!pmd85session_fujinet_running(g_session))
            pmd_app_toast("The built-in FujiNet is not running");
        else
            ShellExecuteW(NULL, L"open", pmd_w(pmd85session_fujinet_webui_url(g_session)), NULL, NULL,
                          SW_SHOWNORMAL);
        break;
    case IDM_FUJINET_LOG:
        if (pmd85session_fujinet_external(g_session))
            pmd_app_toast("FujiNet is external: see its own console");
        else
            pmd_fujinet_log_show(g_hwnd, g_session);
        break;
    case IDM_FUJINET_RESTART: fujinet_restart(); break;
    case IDM_IMPORT_SD:       import_sd(); break;
    case IDM_SD_FOLDER: {
        const char *path = pmd85session_sd_path(g_session);
        if (!path || !*path) {
            pmd_app_toast("No FujiNet SD folder");
            break;
        }
        SHCreateDirectoryExW(NULL, pmd_w(path), NULL);
        ShellExecuteW(NULL, L"open", pmd_w(path), NULL, NULL, SW_SHOWNORMAL);
        break;
    }
    case IDM_PREFERENCES:     pmd_prefs_show(g_hwnd, g_session); break;
    case IDM_ABOUT:           about(); break;
    case IDM_EXIT:            DestroyWindow(g_hwnd); break;
    default: break;
    }
}

/* ---- the window ------------------------------------------------------------------------------- */

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;   /* the display child covers the client */
    case WM_SIZE:
        layout();
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (pmd_app_key(msg, wp, lp))
            return 0;
        break;
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
        return 0;   /* the keys went by position, with their character */
    case WM_SYSCOMMAND:
        /* F10 and a lone Alt are the PMD's: no menu from the keyboard, but
         * Alt+Space's system menu */
        if ((wp & 0xFFF0) == SC_KEYMENU && lp != ' ')
            return 0;
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE)
            pmd85session_release_all(g_session);
        break;
    case WM_ENTERMENULOOP:
        pmd85session_release_all(g_session);
        break;
    case WM_INITMENUPOPUP:
        if ((HMENU)wp == g_disk_menu)
            rebuild_disk_menu();
        break;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
    case WM_MOUSELEAVE:
        on_mouse(msg, wp, lp);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && g_ptr_hidden) {
            SetCursor(NULL);
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        if (((const DRAWITEMSTRUCT *)lp)->hwndItem == g_status) {
            draw_leds((const DRAWITEMSTRUCT *)lp);
            return TRUE;
        }
        break;
    case WM_TIMER:
        if (wp == IDT_STATUS) {
            status_tick();
        } else if (wp == IDT_TOAST) {
            KillTimer(hwnd, IDT_TOAST);
            ShowWindow(g_toast, SW_HIDE);
        }
        return 0;
    case WM_APP_FUJINET_DONE:
        EnableMenuItem(g_menu, IDM_FUJINET_RESTART, MF_ENABLED);
        if ((int)wp == 0)
            pmd_app_toast("FujiNet restarted");
        else
            toast_error();
        return 0;
    case WM_COMMAND:
        command(LOWORD(wp));
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_STATUS);
        KillTimer(hwnd, IDT_TOAST);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSEXW wc;
    MSG msg;
    (void)prev;
    (void)cmd;

    SetProcessDPIAware();
    {
        INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES |
                                                     ICC_TAB_CLASSES | ICC_PROGRESS_CLASS |
                                                     ICC_STANDARD_CLASSES };
        InitCommonControlsEx(&icc);
    }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    g_session = pmd85session_new(NULL);
    if (!g_session) {
        MessageBoxW(NULL, L"Could not create the session.", L"FujiNet Go PMD 85", MB_ICONERROR);
        return 1;
    }
    {
        pmd85session_start_opts opts;
        pmd85session_default_opts(g_session, &opts);
        pmd85session_start(g_session, &opts);
    }

    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"Pmd85MainWindow";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&wc);
    {
        WNDCLASSW tc;
        memset(&tc, 0, sizeof tc);
        tc.lpfnWndProc = toast_proc;
        tc.hInstance = inst;
        tc.lpszClassName = L"Pmd85Toast";
        RegisterClassW(&tc);
    }

    g_menu = build_menu();
    g_hwnd = CreateWindowExW(0, L"Pmd85MainWindow", L"FujiNet Go PMD 85", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, S(960), S(800), NULL, g_menu, inst, NULL);
    if (!g_hwnd)
        return 1;
    g_status = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                               0, 0, 0, 0, g_hwnd, NULL, inst, NULL);
    SendMessageW(g_status, WM_SETFONT, (WPARAM)pmd_ui_font(), TRUE);
    g_display = pmd85_display_create(g_hwnd, g_session);
    g_toast = CreateWindowExW(0, L"Pmd85Toast", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1, g_hwnd, NULL,
                              inst, NULL);
    pmd_app_apply_display();
    layout();
    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    g_last_rom_loads = pmd85session_rom_loads(g_session, NULL);
    g_pad_event = pmd85session_gamepad_last_event(g_session, NULL, 0);
    SetTimer(g_hwnd, IDT_STATUS, 250, NULL);
    status_tick();
    show_start_warnings();

    /* Developer affordances: open a window alongside the main one. */
    if (getenv("PMD85_OPEN_CONTROLLERS"))
        pmd_controllers_toggle(g_hwnd, g_session);
    if (getenv("PMD85_OPEN_TAPE"))
        pmd_tape_window_show(g_hwnd, g_session);
    if (getenv("PMD85_OPEN_SETTINGS"))
        pmd_prefs_show(g_hwnd, g_session);
    if (getenv("PMD85_OPEN_DEBUGGER")) {
        pmd85_debugger_show(g_hwnd, g_session);
        /* "run": open it, but leave the machine running */
        if (!strcmp(getenv("PMD85_OPEN_DEBUGGER"), "run")) pmd85debug_resume(pmd85session_debugger(g_session));
    }
    pmd_devgrab_run(g_hwnd, g_session);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (pmd85_debugger_pretranslate(&msg) || pmd_controllers_pretranslate(&msg) ||
            pmd_tape_pretranslate(&msg) || pmd_prefs_pretranslate(&msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    pmd85_display_destroy();
    pmd85session_free(g_session);
    CoUninitialize();
    return (int)msg.wParam;
}
